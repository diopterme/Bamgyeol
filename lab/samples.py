"""샘플 영상 자리: 검증·평가대가 함께 쓰는 이름 → 폴더(sample/ 아래).
jian·maebang 원본은 지워져 검증 도구는 lab/out 캐시만 읽음, cheong·cheong_motion 은 있음."""
import os

DAYNIGHT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "sample", "daynight")
SAMPLES = {"jian": f"{DAYNIGHT}/jian", "maebang": f"{DAYNIGHT}/maebang"}
# 청량산 은하수 두 편: 영상(output.mov)·JXL 이 한 폴더에, RAW 없음
_CHEONG = os.path.join(DAYNIGHT, "..", "2022.07.01 Cheongnyang Mountain Chukyung Peak Milky Way {}Timelapse Bonghwa-gun South Korea")
SAMPLES.update(cheong=_CHEONG.format(""), cheong_motion=_CHEONG.format("Motion "))


def video_path(name):
    flat = f"{SAMPLES[name]}/output.mov"
    return flat if os.path.isfile(flat) else f"{SAMPLES[name]}/video/output.mov"
