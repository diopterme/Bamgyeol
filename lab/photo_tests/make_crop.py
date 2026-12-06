"""청량산 JXL 일부 장을 잘라 16비트 PQ TIFF 폴더로(사진 묶음 길 시험용, 원본 색 표시·EXIF 그대로)."""
import os, sys
LAB = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, LAB)
from concurrent.futures import ThreadPoolExecutor
from loaders import load_jxl
from media_out import decide_output, write_image

C = f"{LAB}/../sample/2022.07.01 Cheongnyang Mountain Chukyung Peak Milky Way Timelapse Bonghwa-gun South Korea"
out, first, n = sys.argv[1], int(sys.argv[2]), int(sys.argv[3])
Y, X, H, W = 3300, 3600, 864, 1536          # 지평선 걸친 하늘 + 땅
os.makedirs(out, exist_ok=True)
s, _ = decide_output({"primaries": "bt2020", "transfer": "pq", "bits": 16}, "tiff")
def one(i):
    src = f"{C}/IMG_{i:04d}.jxl"
    write_image(f"{out}/IMG_{i:04d}.tif", load_jxl(src)[Y:Y + H, X:X + W], s, exif_from=src)
with ThreadPoolExecutor(3) as ex:
    list(ex.map(one, range(first, first + n)))
