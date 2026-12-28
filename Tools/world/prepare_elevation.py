"""ETOPO 2022 GeoTIFF(타일 256x256, float32)를 변환기와 make_world_tiles.py가 바로 읽는 단순한 파일로 바꾼다.

사용법: python -I prepare_elevation.py <ETOPO tif> <결과.bin>
결과: int32 가로, int32 세로, float64 서쪽 경도, float64 북쪽 위도, float64 칸 크기(도), float32 높이(북서쪽부터)
"""
import struct
import sys
import zlib

import numpy as np

# TIFF 자료형 번호 -> 바이트 수, struct 형식 글자
SIZES = {1: 1, 2: 1, 3: 2, 4: 4, 5: 8, 11: 4, 12: 8}
CODES = {1: "B", 3: "H", 4: "I", 11: "f", 12: "d"}


# TIFF 태그를 읽어 번호 -> 값 목록으로 반환
def read_tags(data):
    count = struct.unpack_from("<H", data, offset := struct.unpack_from("<I", data, 4)[0])[0]
    tags = {}
    for i in range(count):
        tag, kind, number, value = struct.unpack_from("<HHII", data, offset + 2 + i * 12)
        if kind not in CODES:
            continue
        where = value if SIZES[kind] * number > 4 else offset + 2 + i * 12 + 8
        tags[tag] = struct.unpack_from(f"<{number}{CODES[kind]}", data, where)
    return tags


# GeoTIFF 압축을 풀어 단순한 고도 파일로 저장
def main(source, target):
    data = open(source, "rb").read()
    if data[:4] != b"II*\0":
        raise SystemExit("TIFF 형식이 아님")
    tags = read_tags(data)
    width, height, size = tags[256][0], tags[257][0], tags[322][0]
    if tags[259][0] != 8 or tags[317][0] != 3 or tags[258][0] != 32:
        raise SystemExit("예상한 압축 방식이 아님")

    # 타일마다 압축을 풀어 큰 격자에 놓음
    grid = np.zeros((height, width), "<f4")
    across = (width + size - 1) // size  # 가로 방향 타일 수
    for i, (offset, length) in enumerate(zip(tags[324], tags[325])):
        raw = np.frombuffer(zlib.decompress(data[offset:offset + length]), np.uint8).reshape(size, size * 4)
        raw = np.cumsum(raw, axis=1, dtype=np.uint8)                       # 앞 바이트와의 차이로 저장돼 있음
        values = raw.reshape(size, 4, size)[:, ::-1].transpose(0, 2, 1).copy().view("<f4")[:, :, 0]  # 위 바이트부터 따로 모여 있음
        y, x = i // across * size, i % across * size
        grid[y:y + size, x:x + size] = values[:height - y, :width - x]
    grid[~np.isfinite(grid) | (grid < -20000)] = 0
    step, west, north = tags[33550][0], tags[33922][3], tags[33922][4]
    with open(target, "wb") as file:
        file.write(struct.pack("<ii3d", width, height, west, north, step))
        file.write(grid.tobytes())
    print(f"{width}x{height}, 서쪽 {west}, 북쪽 {north}, 칸 {step}, 높이 {grid.min():.1f} ~ {grid.max():.1f}")


main(*sys.argv[1:3])
