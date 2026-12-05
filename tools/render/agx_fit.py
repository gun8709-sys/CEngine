# -*- coding: utf-8 -*-
# AgX 톤매핑 기본 곡선 맞춤 (shaders/tonemap.frag.hlsl 의 AgXCurve 계수 재현용, CustomEngine_25).
# Blender 에 들어 있는 Python 으로 실행한다 (PyOpenColorIO·numpy 포함):
#   "C:\Program Files\Blender Foundation\Blender 5.2\5.2\python\bin\python.exe" -I tools\render\agx_fit.py [config.ocio 경로]
# 하는 일:
#   1) Blender OCIO «AgX» 뷰 변환으로 회색 램프(AgX Log 0~1, 501 표본)를 통과시켜 표시 sRGB 값을 얻는다
#   2) 엔진 파이프라인(곡선 값^2.2 → 선형 → sRGB)이 같은 값을 내도록 곡선 목표 = (sRGB 디코딩 값)^(1/2.2) 에 8차 다항식을 맞춘다
#   3) 엔진 근사(Rec.2020 inset/outset + 맞춘 곡선 + 로그 대비 룩)를 Blender «AgX - Medium High Contrast» 와 회색·색 표본에서 비교해 출력한다
# 결과 계수는 셰이더에 직접 적는다 (Blender 의 LUT 파일을 배포물에 넣지 않는다).
import math, sys
sys.stdout.reconfigure(encoding="utf-8")
import numpy as np
import PyOpenColorIO as OCIO

CONFIG = sys.argv[1] if len(sys.argv) > 1 else r"C:\Program Files\Blender Foundation\Blender 5.2\5.2\datafiles\colormanagement\config.ocio"
cfg = OCIO.Config.CreateFromFile(CONFIG)


def processor(look):
    g = OCIO.GroupTransform()
    if look:
        g.appendTransform(OCIO.LookTransform(src="Linear Rec.709", dst="Linear Rec.709", looks=look))
    g.appendTransform(OCIO.DisplayViewTransform(src="Linear Rec.709", display="sRGB", view="AgX"))
    return cfg.getProcessor(g).getDefaultCPUProcessor()


BASE = processor(None)
MHC = processor("AgX - Medium High Contrast")
MN, MX = -12.47393, 12.5260688117  # AgX Log 범위 (config.ocio AllocationTransform lg2)
PIVOT = (math.log2(0.18) - MN) / (MX - MN)
DEG = 8


def srgb_decode(s):
    s = min(max(s, 0.0), 1.0)
    return s / 12.92 if s <= 0.04045 else ((s + 0.055) / 1.055) ** 2.4


def srgb_encode(c):
    c = min(max(c, 0.0), 1.0)
    return c * 12.92 if c <= 0.0031308 else 1.055 * c ** (1 / 2.4) - 0.055


xs = np.linspace(0.0, 1.0, 501)
ys = np.array([srgb_decode(BASE.applyRGB([2.0 ** (MN + x * (MX - MN))] * 3)[1]) ** (1 / 2.2) for x in xs])
coef = np.polyfit(xs, ys, DEG)
print("AgXCurve 계수 (높은 차수부터, Horner):")
print("  " + ", ".join("%.9g" % c for c in coef))

TO2020 = np.array([[0.6274, 0.3293, 0.0433], [0.0691, 0.9195, 0.0113], [0.0164, 0.0880, 0.8956]])
FROM2020 = np.array([[1.6605, -0.5876, -0.0728], [-0.1246, 1.1329, -0.0083], [-0.0182, -0.1006, 1.1187]])
INSET = np.array([[0.856627153315983, 0.0951212405381588, 0.0482516061458583],
                  [0.137318972929847, 0.761241990602591, 0.101439036467562],
                  [0.11189821299995, 0.0767994186031903, 0.811302368396859]])
OUTSET = np.array([[1.1271005818144368, -0.11060664309660323, -0.016493938717834573],
                   [-0.1413297634984383, 1.157823702216272, -0.016493938717834257],
                   [-0.14132976349843826, -0.11060664309660294, 1.2519364065950405]])


def engine(lin, contrast):
    c = INSET @ (TO2020 @ np.array(lin, float))
    c = np.clip((np.log2(np.maximum(c, 1e-10)) - MN) / (MX - MN), 0, 1)
    if contrast != 1.0:
        c = np.clip((c - PIVOT) * contrast + PIVOT, 0, 1)
    c = np.maximum(np.polyval(coef.astype(np.float32), c.astype(np.float32)), 0)
    c = np.maximum(OUTSET @ c, 0) ** 2.2
    return [srgb_encode(v) for v in FROM2020 @ c]


for name, proc, k in (("AgX Base", BASE, 1.0), ("AgX - Medium High Contrast", MHC, 1.2)):
    grey = [max(abs(a - b) for a, b in zip(proc.applyRGB([0.18 * 2 ** ev] * 3), engine([0.18 * 2 ** ev] * 3, k))) * 255 for ev in range(-8, 6)]
    cols = []
    for c in ([1, 0.05, 0.05], [0.05, 1, 0.05], [0.05, 0.05, 1], [0.05, 0.6, 0.7], [0.6, 0.5, 0.3], [0.5, 0.3, 0.2]):
        for s in (0.05, 0.18, 1.0, 4.0):
            v = [x * s for x in c]
            cols.append(max(abs(a - b) for a, b in zip(proc.applyRGB(v), engine(v, k))) * 255)
    print("%s (룩 대비 %.2f): 회색 -8~+5 EV 최대 %.1f/255, 색 표본 최대 %.1f 평균 %.1f/255" % (name, k, max(grey), max(cols), sum(cols) / len(cols)))
