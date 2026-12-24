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
TERRAIN, IMAGE, POLAR_IMAGE, POLAR_HEIGHT = 1, 3, 4, 5
STEP, BASE = 0.25, -200.0
MAX_LAT = math.degrees(math.atan(math.sinh(math.pi)))
GLOBAL_ZOOM, KOREA_ZOOM = 8, 11
KOREA = (120.0, 31.0, 134.9, 44.9)  # 9줌부터 만드는 범위 (서, 남, 동, 북)
BORDER = [(124.5, 37.6), (126.1, 37.6), (126.68, 37.95), (127.1, 38.25), (127.8, 38.32), (128.36, 38.62), (132.0, 38.62)]
POLAR_COLUMNS, POLAR_ROWS = 256, 16


def tile_id(layer, z, x, y):
    return layer << 58 | z << 52 | x << 26 | y


def tile_lon(x, z):
    return x / 2 ** z * 360 - 180


def tile_lat(y, z):
    return np.degrees(np.arctan(np.sinh(np.pi * (1 - 2 * y / 2 ** z))))


def in_south_korea(lon, lat):  # Engine/World/WorldFrame.h의 IsSouthKorea와 같아야 함
    inside = (lon >= 124.5) & (lon <= 132.0) & (lat >= 32.9) & (lat <= 38.7)
    inside &= ~((lat < 34.8) & (lon > 129.0))
    return inside & (lat < np.interp(lon, [p[0] for p in BORDER], [p[1] for p in BORDER]))


class Grid:
    def __init__(self, path):
        with open(path, "rb") as f:
            self.width, self.height, self.west, self.north, self.step = struct.unpack("<ii3d", f.read(32))
        self.values = np.memmap(path, "<f4", "r", 32, (self.height, self.width))

    def covers(self, west, south, east, north):
        return west >= self.west and east <= self.west + self.width * self.step and north <= self.north and south >= self.north - self.height * self.step

    def sample(self, lon, lat):  # lon, lat은 1차원. 격자를 보간하고 바다는 0m
        x = (lon - self.west) / self.step - 0.5
        y = np.clip((self.north - lat) / self.step - 0.5, 0, self.height - 1.001)
        wrap = self.width * self.step > 359
        x = x % self.width if wrap else np.clip(x, 0, self.width - 1.001)
        c, r = np.floor(x).astype(int), np.floor(y).astype(int)
        u, v = (x - c)[None, :], (y - r)[:, None]
        c1 = (c + 1) % self.width
        used, place = np.unique(np.concatenate([c, c1]), return_inverse=True)  # 필요한 칸만 읽음
        left, right = place[:len(c)], place[len(c):]
        rows = np.maximum(self.values[r.min():r.max() + 2][:, used], 0)
        r = r - r.min()
        top = rows[r][:, left] * (1 - u) + rows[r][:, right] * u
        bottom = rows[r + 1][:, left] * (1 - u) + rows[r + 1][:, right] * u
        return top * (1 - v) + bottom * v

    def mean(self, lon, lat, size_lon, size_lat):  # 격자점 둘레 넓이의 평균 (넓은 줌에서 봉우리가 들쭉날쭉하지 않게)
        n = max(1, min(8, round(size_lon / self.step / 1.5)))
        total = 0
        for i in range(n):
            for j in range(n):
                total = total + self.sample(lon + size_lon * ((i + 0.5) / n - 0.5), np.clip(lat + size_lat * ((j + 0.5) / n - 0.5), -90, 90))
        return total / (n * n)


def pack(raw):
    return struct.pack("<I", len(raw)) + zlib.compress(raw, 6)


def encode_terrain(heights):
    q = np.clip(np.rint((heights - BASE) / STEP), 0, 65535).astype(np.int64)
    d = np.diff(np.diff(np.pad(q, ((1, 0), (1, 0))), axis=0), axis=1)
    d = (d + 32768) % 65536 - 32768
    zigzag = ((d << 1) ^ (d >> 63)) & 0xFFFF
    return pack(b"\0" + (zigzag & 255).astype(np.uint8).tobytes() + (zigzag >> 8).astype(np.uint8).tobytes())


def decode_terrain(blob):
    a = np.frombuffer(zlib.decompress(blob[4:]), np.uint8)
    n = 67 * 67
    q = a[1:1 + n].astype(np.int64) | a[1 + n:].astype(np.int64) << 8
    d = ((q >> 1) ^ -(q & 1)).reshape(67, 67)
    return (np.cumsum(np.cumsum(d, 0), 1) & 0xFFFF) * 0.05 - 200


def terrain_tile(job):
    z, x, y = job
    columns, rows = x + np.arange(-1, 66) / 64, y + np.arange(-1, 66) / 64
    lon, lat = tile_lon(columns, z), tile_lat(np.clip(rows, 0, 2 ** z), z)
    size_lon = 360 / 2 ** z / 64
    size_lat = abs(lat[34] - lat[33])
    near = state["near"]
    grid = near if z >= 6 and near.covers(lon[0] - 0.1, lat[-1] - 0.1, lon[-1] + 0.1, lat[0] + 0.1) else state["world"]
    h = grid.mean(lon, lat, size_lon, size_lat)
    if z >= 5 and lon[-1] > 124.4 and lon[0] < 132.1 and lat[0] > 32.8 and lat[-1] < 38.8:  # 우리나라 안은 등고선으로 만든 높이
        row = state["db"].execute("SELECT data FROM tiles WHERE id=?", (tile_id(TERRAIN, z, x, y),)).fetchone()
        korea = decode_terrain(row[0]) if row else np.zeros((67, 67))
        lon2, lat2 = np.meshgrid(lon, lat)
        inside = in_south_korea(lon2, lat2) & ~((lat2 > 37.9) & (lon2 < 128.4) & (h > 10))  # 휴전선 근처의 빈틈은 세계 고도로
        h = np.where(inside | (korea > 0.12), korea, h)
    if not h.any():
        return None  # 바다
    return tile_id(TERRAIN, z, x, y), encode_terrain(h)


def start(world, near, korea):
    global state
    state = {"world": Grid(world), "near": Grid(near), "db": sqlite3.connect("file:" + korea.replace("\\", "/") + "?mode=ro", uri=True)}


def load_part(path, half):  # half: 줄여서 읽을 크기
    image = Image.open(path)
    if half > 1:
        image.draft("RGB", (21600 // half, 21600 // half))
    image = image.convert("RGB")
    return np.asarray(image.resize((21600 // half,) * 2, Image.BOX) if image.size[0] != 21600 // half else image)


def image_rows(job):  # 원본 한 장(경도 90도, 위도 90도)이 덮는 줌 7 타일
    path, column, isSouth, zoom = job
    part = load_part(path, 1)
    n, size = 2 ** zoom, 512
    out = []
    step = 90 / 21600
    first = n // 2 if isSouth else 0
    for y in range(first, first + n // 2):
        lat = tile_lat(y + (np.arange(size) + 0.5) / size, zoom)
        rows = np.clip(((0 if isSouth else 90) - lat) / step - 0.5, 0, 21598.999)
        r = rows.astype(int)
        v = (rows - r)[:, None, None].astype(np.float32)
        band = part[r].astype(np.float32) * (1 - v) + part[r + 1].astype(np.float32) * v
        for x in range(column * n // 4, (column + 1) * n // 4):
            c = np.clip((tile_lon(x + (np.arange(size) + 0.5) / size, zoom) + 180 - column * 90) / step - 0.5, 0, 21598.999)
            i = c.astype(int)
            u = (c - i)[None, :, None].astype(np.float32)
            tile = band[:, i] * (1 - u) + band[:, i + 1] * u
            tile = np.rint(tile).clip(0, 255).astype(np.uint8)
            small = np.rint(tile.reshape(256, 2, 256, 2, 3).mean((1, 3))).astype(np.uint8)
            out.append((zoom, x, y, encode_image(tile), small if zoom else None))
    return [(z, x, y, data, s.tobytes()) for z, x, y, data, s in out]


def encode_image(pixels):
    f = io.BytesIO()
    Image.fromarray(pixels).save(f, "JPEG", quality=82, subsampling=0 if pixels.shape[0] < 512 else 2, optimize=True)
    return f.getvalue()


def make_images(folder, store):
    def path(column, isSouth):
        return os.path.join(folder, f"world.topo.bathy.200407.3x21600x21600.{'ABCD'[column]}{2 if isSouth else 1}.jpg")

    level = {}
    jobs = [(path(c, s), c, s, 7) for c in range(4) for s in (False, True)]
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
        store([(tile_id(IMAGE, z, x, y), encode_image(p)) for (x, y), p in parents.items()])
        level = parents
    # 극지방: 극을 가운데 둔 그림. 가운데에서의 거리는 위도에 비례
    size = 1024
    parts = {s: [load_part(path(c, s), 4) for c in range(4)] for s in (False, True)}
    axis = (np.arange(size) + 0.5) / size * 2 - 1
    px, py = np.meshgrid(axis, axis)
    radius = np.minimum(np.hypot(px, py), 1.0) * (90 - 84.8)
    lon = np.degrees(np.arctan2(py, px)) % 360
    for index, isSouth in enumerate((False, True)):
        whole = np.hstack(parts[isSouth])
        row = (radius / 90 * 5400) if not isSouth else (5400 - radius / 90 * 5400)
        column = ((lon + 180) % 360) / 360 * 21600
        store([(tile_id(POLAR_IMAGE, 0, index, 0), encode_image(whole[np.clip(row, 0, 5399).astype(int), np.clip(column, 0, 21599).astype(int)]))])


def make_polar_heights(world, store):
    grid = Grid(world)
    lon = -180 + np.arange(POLAR_COLUMNS + 1) * 360 / POLAR_COLUMNS
    for index, sign in enumerate((1, -1)):
        lat = sign * np.linspace(MAX_LAT, 90, POLAR_ROWS + 1)
        store([(tile_id(POLAR_HEIGHT, 0, index, 0), pack(np.stack([grid.sample(lon, np.array([v]))[0] for v in lat]).astype("<f4").tobytes()))])


def main(world, near, korea, images, target, what="all"):
    begin = time.time()
    db = sqlite3.connect(target)
    db.executescript("PRAGMA journal_mode=OFF; PRAGMA synchronous=OFF; CREATE TABLE IF NOT EXISTS tiles(id INTEGER PRIMARY KEY, data BLOB); CREATE TABLE IF NOT EXISTS meta(name TEXT PRIMARY KEY, value TEXT);")

    def store(rows):
        db.executemany("INSERT OR REPLACE INTO tiles VALUES(?,?)", rows)
        db.commit()

    if what in ("terrain", "all"):
        db.execute("DELETE FROM tiles WHERE id < ?", (tile_id(2, 0, 0, 0),))
        jobs = [(z, x, y) for z in range(GLOBAL_ZOOM + 1) for y in range(2 ** z) for x in range(2 ** z)]
        for z in range(GLOBAL_ZOOM + 1, KOREA_ZOOM + 1):
            n = 2 ** z
            rows = [int((1 - math.asinh(math.tan(math.radians(v))) / math.pi) / 2 * n) for v in (KOREA[3], KOREA[1])]
            jobs += [(z, x, y) for y in range(rows[0], rows[1] + 1) for x in range(int((KOREA[0] + 180) / 360 * n), int((KOREA[2] + 180) / 360 * n) + 1)]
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
