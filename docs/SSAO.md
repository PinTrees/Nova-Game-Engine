# Screen Space Ambient Occlusion (SSAO)

Unity URP 의 **Screen Space Ambient Occlusion** 과 같은 값을 **Volume** 효과로 다룹니다. 깊이 프리패스의 노멀 · 깊이로 물체가 맞닿은 곳 · 모서리 · 틈의 환경광을 가립니다. Volume 이라 장소마다 (Local Volume) 다르게 섞을 수 있습니다.

계산은 **GTAO** (Ground Truth Ambient Occlusion, Jimenez 2016) 입니다 — Unreal 의 GTAO (`r.AmbientOcclusion.Method=1`) · HDRP 의 Ambient Occlusion 과 같은 호라이즌 기반 방식에, 알베도에 따른 **다중 반사** 와 **반사광 가림** 까지 (2026-12-03, 예전 반구 표본 SSAO 를 바꿈).
큰 규모의 가림 (나무 수관 안 · 아래 같은 m 단위) 은 화면 공간 밖이라 따로 — 차세대 나무의 수관 빛 부피 ([FOLIAGE_NEXTGEN](FOLIAGE_NEXTGEN.md), Unreal 의 Distance Field AO 역할) 가 맡습니다.

![SSAO](images/ssao_volume.webp)

## 쓰는 법

1. 씬의 **Global Volume** (또는 Local Volume) 을 고르고 Profile 의 **Add Override > Lighting > Screen Space Ambient Occlusion**
2. 바꿀 칸의 덮어쓰기를 켜고 값을 줍니다. 기본 = **켜짐** (URP 기본 렌더러처럼), 끄려면 **Enable** 을 끕니다
3. 모든 Lit 재질 · 지형 · 나무 · 바위 · 디테일에 적용됩니다 (재질마다 켜는 칸은 없다 — Unity 와 같음). Game 뷰 · Scene 뷰 모두

## Inspector

| 항목 | 기본 | 뜻 |
|------|------|-----|
| Enable | 켬 | 끄면 AO 맵을 흰색으로 (계산하지 않음) |
| Intensity | 1 | 가려짐 세기 (0 ~ 4, 0 = 없음). AO = 보이는 몫의 (2.2 × Intensity) 제곱 — 1 = Unreal 의 AO Power 2 · XeGTAO 의 Final Value Power 2.2 |
| Radius | 0.5 m | 표본 반지름 (뷰 공간). 크면 넓게 어두워진다 |
| Direct Lighting Strength | 0.25 | 직접광 (해 · 점광) 에도 곱하는 몫. 0 = 환경광만, 1 = 모두 |
| Samples | Medium | GTAO 슬라이스 × 쪽마다 걸음: Low 1 × 3 · Medium 2 × 3 · High 3 × 4 (픽셀마다 깊이 표본 6 · 12 · 24) |
| Falloff Distance | 100 m | 카메라에서 이 거리까지 (끝 20 % 에서 사라진다) |
| Temporal Accumulation | 켬 | 프레임마다 표본 무늬를 돌리고 지난 결과와 섞는다 (HDRP 와 같음). TAA 의 지터로 깜빡이던 AO 가 고르다 |
| Full Resolution | 끔 | AO 를 화면 크기로 계산 (기본 = 반 해상도 — URP 의 Downsample). 약 2.5 배 비용 |

## 동작 (엔진 안)

- 깊이 프리패스가 뷰 노멀 · 뷰 깊이를 그린다 (`28. SsaoNormalDepth.fx` — SSR · 데칼 · DoF 도 이것을 쓴다)
- **AO = GTAO** (`28. Ssao.fx`, 기본 반 해상도): 픽셀의 뷰 위치를 깊이와 화면 방향으로 되짚고, 화면 방향 슬라이스 (시선과 화면 방향 ω 가 이루는 평면) 마다
  양쪽으로 걸으며 깊이가 막는 가장 높은 각 (호라이즌) 을 찾는다. 노멀을 슬라이스 평면에 내린 각 n 둘레로 두 호라이즌 사이를 코사인 가중으로 적분 (논문의 식).
  - 표본은 반지름 (Radius, m) 의 화면 크기 안에서 가까운 쪽에 몰리고 (s²), 거리 감쇠 (반지름의 38.5 % 까지 1 → 반지름에서 0) 로 반지름 밖 물체는 가리지 않는다 — 앞에 떠 있는 물체의 윤곽에 후광이 없다
  - 슬라이스 값을 **가리지 않았을 때의 값 (cos n + n sin n) 으로 나눈 비** (Σ 보임 / Σ 열림) 로 모은다: 평평한 면은 슬라이스 각과 상관없이 정확히 1.
    슬라이스 하나의 값은 비스듬한 면일수록 크게 흔들려 (75° 면: 0.26 ~ 1.52, 평균 1) 처음 판처럼 0 ~ 1 로 자르면 1 넘는 쪽만 잘려 바닥 · 비스듬한 면이 옅게 가려졌다
  - 깊이 · 노멀 맵이 RGBA16F 라 반정밀 깊이의 계단이 평평한 면을 스스로 가리지 않게 중심을 노멀 쪽으로 깊이의 0.1 % 띄운다
  - 슬라이스 각 · 걸음 위치는 픽셀마다 Interleaved Gradient Noise (이웃 텍셀끼리 고르게 흩어져 가장자리를 지키는 흐림이 좁은 면에서도 잘 평균한다 — 흰 잡음 텍스처를 쓰던 첫 판은
    비스듬한 옆면 · 윤곽이 프레임마다 깜빡였다), 시간 누적이면 프레임마다 옮긴다. AO = 보이는 몫^(2.2 × Intensity) × (거리 페이드)
  - 화면 방향은 **그 프레임 카메라의 투영에서** (TAA 지터 포함) — 시야각 · 화면비를 바꿔도 바로 맞다
  - 노멀 · 깊이는 늘 **점으로** 읽는다 (반 해상도 = 2 x 2 의 왼쪽 위 픽셀, 방향도 그 픽셀 가운데) — 윤곽을 사이에 둔 값이 섞이지 않는다
- **시간 누적** (Temporal Accumulation): 표본 무늬를 프레임마다 옮기고 (R2 수열), 이번 위치를 지난 프레임의 뷰 · 투영으로 되돌려 히스토리 (AO · 뷰 깊이) 를 찾는다 — Game 뷰는 [모션 벡터](MOTION_VECTORS.md) 로 (움직이는 물체도 따라간다, 지난 깊이를 모르니 깊이 판정은 느슨히). 깊이가 맞을 때만 (가려졌다 드러난 곳은 버림), 이웃 3 x 3 의 범위로 잘라 (옮긴 물체의 잔상 없음) 0.9 의 비중으로 섞는다. Volume 값 · 크기가 바뀌면 히스토리를 버린다
- 가장자리를 지키는 흐림 (노멀이 다르거나 깊이가 깊이의 5 % 넘게 다른 이웃은 섞지 않음) — 시간 누적이면 한 번, 아니면 두 번. Game · Scene 뷰 모두
- **전체 해상도로** (Upsample): 둘레 AO 텍셀 4 개 중 이 픽셀과 깊이 · 노멀이 비슷한 것만 섞는다 — 앞 물체가 뒤의 AO 를 받지 않는다 (윤곽 후광 없음). 32 는 이 전체 해상도 맵을 읽는다
- `32. InstancedBasic.fx` 의 `ShadeLit`: 환경광 (하늘 · Adaptive Probe Volume) × **다중 반사 AO** (`AoMultiBounce` — Jimenez 의 알베도별 식: 밝은 면은 틈에서도 이웃이 튕긴 빛이 남아 덜 어둡고 색이 탁해지지 않는다),
  반사 (프로브 · SSR) × **반사광 가림** (`SpecularOcclusion` — Lagarde 2014: 시선이 비스듬할수록 · 매끈할수록 틈의 반사가 덜 남는다), 직접광 × lerp(1, AO, Direct Lighting Strength). 가림이 없으면 (AO 1) 셋 다 그대로
- Bent normal (가려지지 않은 평균 방향) 은 쓰지 않는다 — 결과 맵 (RGBA16F) 의 gba 는 SSGI 가 쓰고, 텍스처를 늘리면 OpenGL 의 텍스처 32 개 제한에 걸린다
- 반사 프로브 · APV 찍기 · 재질 미리보기에는 없다 (흰 맵)
- 컴퓨트 없이 픽셀 셰이더만 — DirectX 11 · OpenGL 같은 결과 (검사에서 AO 맵 차이 0)
- 파일: `Source/Graphics/DX11/Ssao.*` (타깃 · 계산 · 흐림 · Volume 값), `Source/Graphics/Common/VolumeProfile.cpp` (효과 정의), `Source/Editor/EditorApp.cpp` (두 뷰)

## 예전과 달라진 것 (2026-10-08)

- AO 맵은 계산했지만 **어떤 재질에도 쓰지 않았다** (재질의 숨은 `UseSsaoMap` 칸이 기본 0) → 모든 Lit 에 적용
- 표본이 **1 개** (`PS(1)`) 에 `pow(…, 16)` 로 대비를 올려 거의 0 / 1 인 노이즈를 흐림이 뭉갰다 → 4 · 8 · 14 표본, 세기는 Intensity
- 무작위 방향 텍스처에 float 를 RGBA8 로 그대로 올렸고, 방향을 정규화하지 않았다
- 화면 구석 방향을 뷰를 만들 때의 시야각 · 크기로만 정해, 시야각이 바뀌면 위치를 잘못 되짚었다
- Scene 뷰는 흐림 없이 노이즈 그대로였다
- 값이 셰이더에 고정 (반지름 0.5 m 등) → Volume 으로

## 비용

Game 뷰 1143 x 572, 이 개발 PC (`nova perf` 의 SSAO 단계 GPU 시간):

| 설정 | GPU |
|------|-----|
| 꺼짐 | 0.008 ms |
| 반 해상도 · 시간 누적 없음 | 0.29 ms |
| **반 해상도 · 시간 누적 (기본)** | **0.23 ms** (흐림이 한 번이라 더 싸다) |
| 전체 해상도 | 0.55 ms |
| 전체 해상도 · High (14) | 0.62 ms |

## 2 차 (2026-10-08)

![SSAO 2 차](images/ssao_quality2.webp)

- 윤곽의 얇은 선: AO · 흐림이 전체 해상도 노멀 · 깊이를 **선형으로** 읽어 윤곽을 사이에 둔 깊이 · 노멀이 섞였다 → 점으로, 반 해상도 AO 를 전체로 늘릴 때도 깊이 · 노멀이 비슷한 텍셀만
- 비스듬한 바닥 전체의 옅은 가림 (평균 0.993): 깊이를 읽은 픽셀과 방향을 구한 자리가 반 픽셀 어긋났다 → 같은 픽셀에서 (평균 0.9998)
- 시간 누적 · 전체 해상도 선택 추가. TAA 와 함께 연속 프레임의 AO 차이 0.38 → 0.15 (/255)

## 3 차 — GTAO (2026-12-03)

예전 반구 표본 SSAO 를 GTAO 로 바꿨다 (Unreal 의 `r.AmbientOcclusion.Method=1` · HDRP Ambient Occlusion · XeGTAO 와 같은 식). 타깃 · 시간 누적 · 흐림 · 늘리기 구조와 Volume 값은 그대로.

- 접촉 그늘이 짙고 바르다: 검사 장면 상자 밑 최소 0.52, 맞닿은 곳 평균 0.86, 그림의 맞닿은 곳 밝기 171 → 167 (끔 → 켬). 평평한 바닥 평균 0.9998 · 최소 0.996, 앞에 떠 있는 상자 윤곽 0 %
- Intensity 1 = 보이는 몫의 2.2 제곱 (Unreal AO Power 2 · XeGTAO 2.2). Samples 는 슬라이스 × 걸음 (6 · 12 · 24 표본)
- 32 의 ShadeLit: 알베도별 다중 반사 (`AoMultiBounce`), 반사광 가림 (`SpecularOcclusion`)
- 시간 누적: 히스토리 텍셀이 다른 면이면 둘레 3 x 3 에서 깊이가 맞는 것 — 반 해상도 윤곽 텍셀이 지터마다 앞 · 뒤 면을 오가며 버려지던 것.
  같은 편집기의 두 프레임 차이 (render 의 Culling 장면): 그림 최대 24 → 12, AO 맵 최대 64 → 30 (12 넘는 픽셀 405 → 49)
- 처음 판에서 고친 것: 슬라이스 값을 0 ~ 1 로 잘라 평평한 바닥 · 비스듬한 면이 옅게 가려짐 (바닥 평균 0.9906) → 열린 값으로 나눈 비. 흰 잡음 텍스처 → IGN
- 검사 `ssao` 를 GTAO 에 맞춤: 표본 수 (12 · 6 · 24), 좁은 시야각의 '열린 바닥' 영역 (상자 접촉 그늘이 반지름 0.5 m 까지 내려와 화면 아래 0.88 부터), 닿은 상자 옆면 (반 해상도 1 ~ 2 텍셀 — 0.9 아래), TAA 연속 프레임 차이 (누적 0.5 / 255 아래 — 고정 표본도 이미 0.2 ~ 0.3)
- 그대로 둔 것: Bent normal (결과 맵 채널 · OpenGL 텍스처 제한), 두꺼움 추정 (얇은 물체 뒤 과한 가림 — 거리 감쇠만)

| 설정 (Game 뷰 1143 x 572, `nova perf`) | 예전 SSAO | GTAO |
|------|-----|-----|
| 반 해상도 · 시간 누적 (기본, Medium) | 0.23 ms | 0.24 ms |
| 반 해상도 · 시간 누적 없음 | 0.29 ms | 0.26 ms |
| 반 해상도 · Low / High | — | 0.19 / 0.27 ms |
| 전체 해상도 | 0.55 ms | 0.55 ms |
| 전체 해상도 · High | 0.62 ms | 0.73 ms |

## CLI

```bash
nova ssao info
nova ssao map ao.png --view game
nova set "Global Volume" --component Volume --values '{"profile":"Assets/Settings/MyProfile.volumeprofile"}'
```

- `ssao info`: 이번 프레임에 쓴 값 (enabled · active · intensity · radius · directLightingStrength · samples · falloffDistance · temporalAccumulation · fullResolution) · 결과 크기 `mapSize` · 계산 크기 `aoSize` · 히스토리 (`historyValid` · `accumulatedFrames`)
- `ssao map <png> [--view game|scene]`: AO 맵을 회색 PNG 로 (흰 = 가림 없음) + 평균 · 최소
- Volume Profile JSON 의 효과 이름 `AmbientOcclusion`, 키: `enabled` · `intensity` · `radius` · `directLightingStrength` · `samples` (0 · 1 · 2) · `falloffDistance` · `temporalAccumulation` · `fullResolution`

## 검사

`Tools/tests/run_tests.ps1 -Only ssao` — 바닥 위 상자 · 벽:
끄면 AO 맵이 흰색, 켜면 맞닿은 곳만 어둡고 평평한 바닥 · 하늘은 1 (자기 가림 없음), 최종 그림도 맞닿은 곳만 어두워짐,
Intensity 2 > 1 · 0 = 없음, Radius 1.5 m 가 더 넓게, Samples 4 · 14, Falloff Distance 1 m = 없음, Direct Lighting Strength 1 이 직접광도 가림,
Game 뷰 = Scene 뷰 · 시야각을 좁혀도 바닥이 가려지지 않음, OpenGL = DirectX 11,
2 차: 열린 바닥 평균 ≥ 0.998 (얼룩 없음), 시간 누적의 히스토리, 옮긴 상자의 잔상이 6 프레임 안에 사라짐, Full Resolution (계산 크기 = 화면),
벽 앞 3.5 m 에 떠 있는 상자 둘레에 선 없음 (고정 표본 · 누적 · 전체 해상도 각각), TAA 에서 바닥이 열려 있고 연속 프레임 차이가 줄어듦 (17 항목).

## 아직 · 한계

- 화면 공간의 본래 한계: 화면 밖 · 앞의 물체에 가려진 것은 가리지 못한다
- 뷰 깊이가 16 비트라 카메라를 비스듬히 보는 먼 면에 아주 옅은 가로줄이 남을 수 있다 (검사 장면의 벽: 최소 0.98, 0.99 아래 0.07 %)
- Scene 뷰의 시간 누적은 카메라 움직임만 (모션 벡터는 Game 뷰). 파란 노이즈 · After Opaque (URP) 는 아직
