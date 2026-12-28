"""전 세계 고도와 위성 사진, 우리나라 타일을 합쳐 world.tiles를 만든다.

사용법: python -I make_world_tiles.py <세계 고도.bin> <한반도 고도.bin> <korea.tiles> <Blue Marble 폴더> <결과.tiles> [terrain|image|all]
  고도 .bin은 prepare_elevation.py의 결과. Blue Marble 폴더에는 21600x21600 JPEG 8장(A1~D2)이 있어야 한다.

만드는 타일 (형식은 Engine/World/TileFormat.h)
  지형  줌 0~8 전 세계, 9~11 한반도 둘레. 높이 단위 0.25m. 우리나라 안은 korea.tiles의 높이를 그대로 옮김
  그림  줌 0~6은 256, 줌 7은 512 픽셀 JPEG (약 600m마다 한 점)
  극지방 북위·남위 85.05도 너머의 높이 격자와 그림. 웹 메르카토르 타일이 없는 곳
"""
import io
import math
import os
import sqlite3
import struct
import sys
import time
import zlib
from concurrent.futures import ProcessPoolExecutor

import numpy as np
from PIL import Image

Image.MAX_IMAGE_PIXELS = None
TERRAIN, IMAGE, POLAR_IMAGE, POLAR_HEIGHT = 1, 3, 4, 5  # 타일 종류
STEP = 0.25    # 높이 저장 단위 (m)
BASE = -200.0  # 저장 값 0이 뜻하는 높이 (m)
MAX_LAT = math.degrees(math.atan(math.sinh(math.pi)))  # 웹 메르카토르 타일의 끝 위도
GLOBAL_ZOOM = 8  # 전 세계 지형을 만드는 가장 자세한 줌
KOREA_ZOOM = 11  # 한반도 둘레 지형을 만드는 가장 자세한 줌
KOREA = (120.0, 31.0, 134.9, 44.9)  # 9줌부터 만드는 범위 (서, 남, 동, 북)
BORDER = [(124.5, 37.6), (126.1, 37.6), (126.68, 37.95), (127.1, 38.25), (127.8, 38.32), (128.36, 38.62), (132.0, 38.62)]  # 휴전선 (경도, 위도)
POLAR_COLUMNS, POLAR_ROWS = 256, 16  # 극지방 높이 격자의 칸 수


# 타일 종류, 줌, x, y를 한 정수로 합침
def tile_id(layer, z, x, y):
    return layer << 58 | z << 52 | x << 26 | y


# 타일 x 좌표의 경도
def tile_lon(x, z):
    return x / 2 ** z * 360 - 180


# 타일 y 좌표의 위도
def tile_lat(y, z):
    return np.degrees(np.arctan(np.sinh(np.pi * (1 - 2 * y / 2 ** z))))


# 우리나라 안인지. Engine/World/WorldFrame.h의 IsSouthKorea와 같아야 함
def in_south_korea(lon, lat):
    inside = (lon >= 124.5) & (lon <= 132.0) & (lat >= 32.9) & (lat <= 38.7)
    inside &= ~((lat < 34.8) & (lon > 129.0))
    return inside & (lat < np.interp(lon, [point[0] for point in BORDER], [point[1] for point in BORDER]))


# prepare_elevation.py가 만든 고도 격자
class Grid:
    # 머리글만 읽고 높이는 필요할 때 파일에서 바로 읽음
    def __init__(self, path):
        with open(path, "rb") as file:
            self.width, self.height, self.west, self.north, self.step = struct.unpack("<ii3d", file.read(32))
        self.values = np.memmap(path, "<f4", "r", 32, (self.height, self.width))

    # 범위 전체가 격자 안에 있는지
    def covers(self, west, south, east, north):
        return west >= self.west and east <= self.west + self.width * self.step and north <= self.north and south >= self.north - self.height * self.step

    # 경도 줄과 위도 줄이 만나는 곳의 높이. lon, lat은 1차원. 격자를 보간하고 바다는 0m
    def sample(self, lon, lat):
        x = (lon - self.west) / self.step - 0.5
        y = np.clip((self.north - lat) / self.step - 0.5, 0, self.height - 1.001)
        wrap = self.width * self.step > 359  # 지구 한 바퀴를 덮으면 동쪽 끝과 서쪽 끝을 이음
        x = x % self.width if wrap else np.clip(x, 0, self.width - 1.001)
        column = np.floor(x).astype(int)
        row = np.floor(y).astype(int)
        u = (x - column)[None, :]
        v = (y - row)[:, None]
        next_column = (column + 1) % self.width
        used, place = np.unique(np.concatenate([column, next_column]), return_inverse=True)  # 필요한 칸만 읽음
        left, right = place[:len(column)], place[len(column):]
        rows = np.maximum(self.values[row.min():row.max() + 2][:, used], 0)
        row = row - row.min()
        top = rows[row][:, left] * (1 - u) + rows[row][:, right] * u
        bottom = rows[row + 1][:, left] * (1 - u) + rows[row + 1][:, right] * u
        return top * (1 - v) + bottom * v

    # 격자점 둘레 넓이의 평균 (넓은 줌에서 봉우리가 들쭉날쭉하지 않게)
    def mean(self, lon, lat, size_lon, size_lat):
        count = max(1, min(8, round(size_lon / self.step / 1.5)))  # 한 변에서 뽑는 점 수
        total = 0
        for i in range(count):
            for j in range(count):
                total = total + self.sample(lon + size_lon * ((i + 0.5) / count - 0.5), np.clip(lat + size_lat * ((j + 0.5) / count - 0.5), -90, 90))
        return total / (count * count)


# 원래 길이 4바이트를 앞에 붙여 압축
def pack(raw):
    return struct.pack("<I", len(raw)) + zlib.compress(raw, 6)


# 높이 격자를 이웃 칸과의 차이로 바꿔 압축
def encode_terrain(heights):
    values = np.clip(np.rint((heights - BASE) / STEP), 0, 65535).astype(np.int64)
    delta = np.diff(np.diff(np.pad(values, ((1, 0), (1, 0))), axis=0), axis=1)
    delta = (delta + 32768) % 65536 - 32768
    zigzag = ((delta << 1) ^ (delta >> 63)) & 0xFFFF  # 음수도 작은 양수가 되게
    return pack(b"\0" + (zigzag & 255).astype(np.uint8).tobytes() + (zigzag >> 8).astype(np.uint8).tobytes())


# korea.tiles의 지형 타일을 높이(m) 67x67로 풂. 이 파일의 높이 단위는 0.05m
def decode_terrain(blob):
    raw = np.frombuffer(zlib.decompress(blob[4:]), np.uint8)
    count = 67 * 67
    zigzag = raw[1:1 + count].astype(np.int64) | raw[1 + count:].astype(np.int64) << 8
    delta = ((zigzag >> 1) ^ -(zigzag & 1)).reshape(67, 67)
    return (np.cumsum(np.cumsum(delta, 0), 1) & 0xFFFF) * 0.05 - 200


# 지형 타일 하나를 만들어 (번호, 자료)로 반환. 모두 바다면 None
def terrain_tile(job):
    z, x, y = job
    columns, rows = x + np.arange(-1, 66) / 64, y + np.arange(-1, 66) / 64
    lon, lat = tile_lon(columns, z), tile_lat(np.clip(rows, 0, 2 ** z), z)
    size_lon = 360 / 2 ** z / 64
    size_lat = abs(lat[34] - lat[33])
    near = state["near"]
    grid = near if z >= 6 and near.covers(lon[0] - 0.1, lat[-1] - 0.1, lon[-1] + 0.1, lat[0] + 0.1) else state["world"]
    heights = grid.mean(lon, lat, size_lon, size_lat)
    if z >= 5 and lon[-1] > 124.4 and lon[0] < 132.1 and lat[0] > 32.8 and lat[-1] < 38.8:  # 우리나라 안은 등고선으로 만든 높이
        row = state["db"].execute("SELECT data FROM tiles WHERE id=?", (tile_id(TERRAIN, z, x, y),)).fetchone()
        korea = decode_terrain(row[0]) if row else np.zeros((67, 67))
        lon2, lat2 = np.meshgrid(lon, lat)
        inside = in_south_korea(lon2, lat2) & ~((lat2 > 37.9) & (lon2 < 128.4) & (heights > 10))  # 휴전선 근처의 빈틈은 세계 고도로
        heights = np.where(inside | (korea > 0.12), korea, heights)
    if not heights.any():
        return None  # 바다
    return tile_id(TERRAIN, z, x, y), encode_terrain(heights)


# 작업 프로세스마다 처음 한 번 자료를 엶
def start(world, near, korea):
    global state
    state = {"world": Grid(world), "near": Grid(near), "db": sqlite3.connect("file:" + korea.replace("\\", "/") + "?mode=ro", uri=True)}


# 원본 그림 한 장을 가로세로 half분의 1로 줄여 읽음
def load_part(path, half):
    image = Image.open(path)
    if half > 1:
        image.draft("RGB", (21600 // half, 21600 // half))
    image = image.convert("RGB")
    return np.asarray(image.resize((21600 // half,) * 2, Image.BOX) if image.size[0] != 21600 // half else image)


# 원본 한 장(경도 90도, 위도 90도)이 덮는 줌 7 타일
def image_rows(job):
    path, column, is_south, zoom = job
    part = load_part(path, 1)
    tile_count = 2 ** zoom  # 전 세계 한 변의 타일 수
    size = 512              # 타일 한 변의 픽셀 수
    out = []
    step = 90 / 21600       # 원본 한 픽셀의 크기 (도)
    first = tile_count // 2 if is_south else 0
    for y in range(first, first + tile_count // 2):
        # 세로 방향 보간
        lat = tile_lat(y + (np.arange(size) + 0.5) / size, zoom)
        rows = np.clip(((0 if is_south else 90) - lat) / step - 0.5, 0, 21598.999)
        row = rows.astype(int)
        v = (rows - row)[:, None, None].astype(np.float32)
        band = part[row].astype(np.float32) * (1 - v) + part[row + 1].astype(np.float32) * v
        for x in range(column * tile_count // 4, (column + 1) * tile_count // 4):
            # 가로 방향 보간
            columns = np.clip((tile_lon(x + (np.arange(size) + 0.5) / size, zoom) + 180 - column * 90) / step - 0.5, 0, 21598.999)
            left = columns.astype(int)
            u = (columns - left)[None, :, None].astype(np.float32)
            tile = band[:, left] * (1 - u) + band[:, left + 1] * u
            tile = np.rint(tile).clip(0, 255).astype(np.uint8)
            small = np.rint(tile.reshape(256, 2, 256, 2, 3).mean((1, 3))).astype(np.uint8)
            out.append((zoom, x, y, encode_image(tile), small if zoom else None))
    return [(z, x, y, data, small.tobytes()) for z, x, y, data, small in out]


# 픽셀 배열을 JPEG로 압축
def encode_image(pixels):
    buffer = io.BytesIO()
    Image.fromarray(pixels).save(buffer, "JPEG", quality=82, subsampling=0 if pixels.shape[0] < 512 else 2, optimize=True)
    return buffer.getvalue()


# Blue Marble 그림으로 줌 0~7 타일과 극지방 그림을 만들어 저장
def make_images(folder, store):
    # 원본 그림 경로. column은 서쪽부터 90도씩 A~D
    def path(column, is_south):
        return os.path.join(folder, f"world.topo.bathy.200407.3x21600x21600.{'ABCD'[column]}{2 if is_south else 1}.jpg")

    # 줌 7
    level = {}  # (x, y) -> 256 픽셀로 줄인 그림
    jobs = [(path(column, is_south), column, is_south, 7) for column in range(4) for is_south in (False, True)]
    with ProcessPoolExecutor(3) as pool:  # 한 장을 펼치면 1.4GB라 동시에 3장까지만
        for result in pool.map(image_rows, jobs):
            store([(tile_id(IMAGE, z, x, y), data) for z, x, y, data, _ in result])
            for z, x, y, _, small in result:
                level[x, y] = np.frombuffer(small, np.uint8).reshape(256, 256, 3)
    for z in range(6, -1, -1):  # 넷을 모아 상위 타일. 줄이기 전의 512 픽셀에서 계산
        parents = {}
        for y in range(2 ** z):
            for x in range(2 ** z):
                full = np.vstack([np.hstack([level[2 * x, 2 * y], level[2 * x + 1, 2 * y]]), np.hstack([level[2 * x, 2 * y + 1], level[2 * x + 1, 2 * y + 1]])])
                parents[x, y] = np.rint(full.reshape(256, 2, 256, 2, 3).mean((1, 3))).astype(np.uint8)
        store([(tile_id(IMAGE, z, x, y), encode_image(pixels)) for (x, y), pixels in parents.items()])
        level = parents
    # 극지방: 극을 가운데 둔 그림. 가운데에서의 거리는 위도에 비례
    size = 1024
    parts = {is_south: [load_part(path(column, is_south), 4) for column in range(4)] for is_south in (False, True)}
    axis = (np.arange(size) + 0.5) / size * 2 - 1
    pixel_x, pixel_y = np.meshgrid(axis, axis)
    radius = np.minimum(np.hypot(pixel_x, pixel_y), 1.0) * (90 - 84.8)
    lon = np.degrees(np.arctan2(pixel_y, pixel_x)) % 360
    for index, is_south in enumerate((False, True)):
        whole = np.hstack(parts[is_south])
        row = (radius / 90 * 5400) if not is_south else (5400 - radius / 90 * 5400)
        column = ((lon + 180) % 360) / 360 * 21600
        store([(tile_id(POLAR_IMAGE, 0, index, 0), encode_image(whole[np.clip(row, 0, 5399).astype(int), np.clip(column, 0, 21599).astype(int)]))])


# 북극과 남극의 높이 격자를 만들어 저장
def make_polar_heights(world, store):
    grid = Grid(world)
    lon = -180 + np.arange(POLAR_COLUMNS + 1) * 360 / POLAR_COLUMNS
    for index, sign in enumerate((1, -1)):
        lats = sign * np.linspace(MAX_LAT, 90, POLAR_ROWS + 1)
        store([(tile_id(POLAR_HEIGHT, 0, index, 0), pack(np.stack([grid.sample(lon, np.array([lat]))[0] for lat in lats]).astype("<f4").tobytes()))])


# what(terrain, image, all)에 맞는 타일을 만들어 target에 저장
def main(world, near, korea, images, target, what="all"):
    begin = time.time()
    db = sqlite3.connect(target)
    # 끝까지 만든 뒤 한 번에 저장해, 중간에 멈춰도 원래 파일이 남음
    db.executescript("CREATE TABLE IF NOT EXISTS tiles(id INTEGER PRIMARY KEY, data BLOB); CREATE TABLE IF NOT EXISTS meta(name TEXT PRIMARY KEY, value TEXT);")

    # (번호, 자료) 목록을 타일 파일에 넣음
    def store(rows):
        db.executemany("INSERT OR REPLACE INTO tiles VALUES(?,?)", rows)

    if what in ("terrain", "all"):
        db.execute("DELETE FROM tiles WHERE id < ?", (tile_id(2, 0, 0, 0),))
        jobs = [(z, x, y) for z in range(GLOBAL_ZOOM + 1) for y in range(2 ** z) for x in range(2 ** z)]
        for z in range(GLOBAL_ZOOM + 1, KOREA_ZOOM + 1):
            tile_count = 2 ** z  # 전 세계 한 변의 타일 수
            rows = [int((1 - math.asinh(math.tan(math.radians(lat))) / math.pi) / 2 * tile_count) for lat in (KOREA[3], KOREA[1])]
            jobs += [(z, x, y) for y in range(rows[0], rows[1] + 1)
                     for x in range(int((KOREA[0] + 180) / 360 * tile_count), int((KOREA[2] + 180) / 360 * tile_count) + 1)]
        with ProcessPoolExecutor(10, initializer=start, initargs=(world, near, korea)) as pool:
            rows = [row for row in pool.map(terrain_tile, jobs, chunksize=64) if row]
        store(rows)
        make_polar_heights(world, store)
        print(f"지형 {len(rows)}장 / 후보 {len(jobs)}장, {time.time() - begin:.0f}초", flush=True)
    if what in ("image", "all"):
        make_images(images, store)
        print(f"그림까지 {time.time() - begin:.0f}초", flush=True)
    db.execute("INSERT OR REPLACE INTO meta VALUES('attribution','NOAA NCEI ETOPO 2022, NASA Earth Observatory Blue Marble')")
    db.commit()
    db.close()
    print(f"결과 {os.path.getsize(target) / 1048576:.0f}MB")


if __name__ == "__main__":
    main(*sys.argv[1:])
