# 차세대 식생 규격 (Skeletal) — 나무 6 종 · 덤불 5 종 · 땅 식물 7 종

목표: SpeedTree · Unreal Engine 5.9 수준의 사실적인 나무를 **GPU 본 동역학**과 **텍스처 없는 식 표면**으로 그린다.
수피 · 잎 텍스처를 굽지도 묶지도 않는다 (텍스처 VRAM 0). 1 단계는 참나무, 2 단계에서 활엽수 · 침엽수 5 종을 더했다 (PlantLibrary 의 Showcase 기후대, 흔함 0 — PCG 가 고르지 않는다).

```
nova create tree --name Oak --preset "English Oak (Next-Gen)" --position 0,0,0
```

Tree 컴포넌트의 Inspector > Wind > **Skeletal (GPU Bones)** 를 켠 모든 Tree 꼴 종이 같은 규격을 쓴다.

## 종 (6 종 — PlantLibrary 의 Showcase 기후대, 흔함 0)

| 종 | 잎 꼴 (`TreeParams::ProcLeaf`) | 수피 꼴 (`TreeDesc::ProcBark`) | 꼴 | LOD0 (Debug 생성) |
|---|---|---|---|---|
| English Oak (Next-Gen) | Oak — 갈래 잎 송이 (새순 끝 로제트) | Oak — 판과 깊은 골 | 넓게 퍼진 반구 수관 | 잎 105 k · 627 k 삼각형 · 0.7 초 |
| European Beech (Next-Gen) | Beech — 달걀꼴 · 물결 가장자리 · 두 줄 어긋나기 (납작한 잎 가지), 곧은 곁맥 8 쌍 · 윤기 | Beech — 매끈한 회색 (넓은 일렁임 · 희미한 가로 주름 · 지의류) | 높은 줄기 위 둥근 수관 | 잎 110 k · 936 k · 0.9 초 |
| Silver Birch (Next-Gen) | Birch — 세모꼴 겹톱니 · 2/5 나선 어긋나기 · 처진 잔가지 | Birch — 흰 껍질 + 가로 껍질눈, 밑동 2 m 검은 골, 잔가지 어둡게 | 가는 줄기 · 늘어진 잔가지 | 잎 83 k · 652 k · 0.7 초 |
| Norway Maple (Next-Gen) | Maple — 손바닥 꼴 다섯 갈래 (극좌표 SDF) · 십자 마주나기 · 긴 잎자루, 손바닥 잎맥 | Maple — 잘게 얽힌 얕은 골 | 빽빽한 둥근 수관 | 잎 50 k · 519 k · 0.5 초 |
| Scots Pine (Next-Gen) | Pine — 바늘잎 12 개 부채 (±35°) 다발을 십자로, 잔가지 + 그 위 가지 끝 30 % | Pine — 아래 두꺼운 판 (판마다 높이 어긋남), 줄기 45 % 위 · 굵은 가지는 얇은 주황 껍질 | 곧은 줄기 위 우산 수관 | 카드 112 k · 797 k · 0.8 초 |
| Norway Spruce (Next-Gen) | Spruce — 잔가지를 따라 빗 (가운데 잔가지 · 양쪽 49° 바늘잎) 둘을 십자로 (병 솔), 잔가지 · 그 위 가지 70 % · 굵은 가지 끝 40 % | Spruce — 얇은 비늘 (판마다 높이 · 색 어긋남) | 원뿔 · 늘어진 잔가지 | 카드 38 k · 650 k · 0.5 초 |

- 잎 꼴이 생성기의 배치 (어긋나기 · 마주나기 · 송이 · 다발 · 빗) 와 카드 비율 (폭/길이 — 단풍 1.0, 소나무 0.9, 가문비 0.42, 참나무 0.62) · 접힘 · 덮임 · 떨림을 정하고, 셰이더 (`gTreeProc.z`) 가 같은 꼴로 잎 모양 SDF 와 잎맥 · 앞뒷면을 그린다.
  잎은 자기 난수라 잎 수를 바꿔도 가지 모양이 그대로.
- **바늘잎이 멀어 픽셀보다 가늘면 픽셀 반 폭으로** — 알파 자르기에서 사라져 멀리서 침엽수가 앙상해지지 않게 (덮인 몫이 그대로). 바늘잎 셰이딩: 둥근 단면 (노멀을 크게 굽힘), 뒷면 숨구멍 띠, 밑동 누렇게, 왁스 윤기, 투과 작게.
- 수피 꼴 (`gTreeProc.y`) 은 같은 판 · 골 식 (`TreeBarkPlates` — 칸 폭 · 세로 늘림 · 골 반폭 · 깊이 · 금 · 높이 어긋남) 을 종마다 다른 값으로 쓰고, 너도밤 · 자작은 매끈한 식 + 무늬.
  무늬 색 (자작 껍질눈 · 검은 골, 소나무 주황) = `BarkAccent` (Inspector 의 Accent Color). 소나무 주황 시작 높이 = 줄기 높이의 45 % (`gTreeProc.w`).
- 차세대 규격의 가지 한도 8 000 (예전 나무는 4 000 그대로) — 잔가지가 많아야 수관이 찬다. 본도 그만큼 (가문비 8 555).
- Inspector: Leaves > **Leaf Style**, Bark > **Bark Style** · Accent Color (Skeletal 일 때). 저장 `shape.leafStyle` · `bark.style` · `bark.accent` (Skeletal 만 — 예전 나무 그대로).

## 덤불 (5 종 — 같은 규격, 줄기 여러 개)

Skeletal 나무에서 **`TreeParams.Stems > 1`** 이면 밑동 둘레 (반지름의 1.5 배 안) 에서 줄기 여러 개가 난다 — 황금각으로 돌며 `CardSpread` (Inspector 의 Stem Spread, 도) 만큼 바깥으로 눕고,
높이 65 ~ 100 % · 굵기 60 ~ 100 % 로 조금씩 다르다 (줄기 난수는 따로). 줄기마다 본 체인 (뿌리 본 여럿 — 바람 시뮬레이션은 그대로), 판근 없음.
Inspector: Trunk > **Stems** · **Stem Spread** (Skeletal 일 때). PlantLibrary 의 층은 Shrub, LOD1 30 m · 600 m 까지.

| 덤불 | 꼴 | 잎 꼴 · 배치 | 수피 꼴 | LOD0 |
|---|---|---|---|---|
| Common Hazel (Next-Gen) | 곧은 줄기 9 개 (4 m), 아래부터 잎 가지 | Hazel (둥근 · 겹톱니 · 끝이 짧게 뾰족) · 두 줄 어긋나기 | Birch 식 (매끈한 갈색 껍질 + 껍질눈) | 잎 12.6 k · 141 k 삼각형 |
| Boxwood (Next-Gen) | 짧은 줄기 7 개, 잔가지가 촘촘한 공 (1.4 m, 가지 3 단계) | Elliptic (2 ~ 3 cm) · 마주나기 | Maple 식 (연한 갈색 잔 골) | 잎 41 k · 411 k |
| Rhododendron (Next-Gen) | 구불한 줄기 6 개가 넓게 벌어져 (2.2 m) | Elliptic (가죽질 12 ~ 15 cm) · 송이 (돌려나기) | Beech 식 (매끈) | 잎 9.4 k · 81 k |
| Common Juniper (Next-Gen) | 위로 서는 줄기 5 개 (2.5 m) | Spruce 식 바늘잎 빗 (회청록) | Maple 식 (붉은 갈색) | 카드 5.2 k · 106 k |
| Mountain Pine (Next-Gen) | 바깥으로 눕다 끝이 들리는 줄기 6 개 (2.2 m) | Pine 식 바늘잎 다발 | Spruce 식 (회색 비늘) | 카드 15.6 k · 102 k |

- 새 잎 꼴: **Elliptic** (가장자리 매끈한 타원, 곁맥 6 쌍 희미 — 회양목 · 만병초), **Hazel** (둥근 잎, 밑이 넓게 시작해 40 % 에서 가장 넓고 끝이 짧게 뾰족, 겹톱니).
- **잎 배치를 꼴과 따로** (`TreeParams::LeafArrangement` — Inspector 의 Arrangement, 저장 `leafArrangement`): Auto (꼴의 기본) · Rosette · Two-Ranked · Spiral · Opposite. 만병초 = Elliptic + Rosette.
- **작은 잎이 멀어도 사라지지 않게**: 넓은 잎 · 단풍 잎의 가장자리를 반 픽셀쯤 넓힌다 (바늘잎과 같은 생각 — 회양목 잎은 20 m 에서 1 픽셀 남짓).

## 땅 식물 (7 종 — 풀 · 고사리 · 꽃 · 잎 송이, 본 없이 텍스처 없는 표면)

풀밭 · 숲 바닥 식물은 수가 많고 작아 본 시뮬레이션은 쓰지 않는다 (Unreal 의 풀과 같다 — 정점 바람). 대신 **`TreeParams.ProcSurface`** 로
잎 모양 · 꽃잎을 셰이더 식으로 그린다 (Skeletal 은 늘 켜짐 — `TreeParams::Procedural()`). 메시는 예전 꼴 (Grass · Fern · Flower · Rosette — 밑동 카드 · 꽃대 · 꽃 카드) 그대로,
카드는 사각 (아틀라스 외곽으로 자르지 않는다), 아틀라스 · 임포스터를 만들지 않는다 (텍스처 VRAM 0). Inspector: Leaves > **Procedural Surfaces** · Leaf Style.

| 종 | 꼴 | 잎 꼴 | 그림 |
|---|---|---|---|
| Meadow Grass (Next-Gen) | Grass 0.55 m, 묶음 9 × 풀잎 7 | Grass Blades | 풀잎이 밑동 둘레에서 기울고 휘며 끝으로 뾰족, 끝이 조금 마름 (나란한 잎맥) |
| Tall Grass (Next-Gen) | Grass 1.1 m, 묶음 12 × 6, 크게 휨 | Grass Blades | 넓은 누런 녹색 풀잎 |
| Lady Fern (Next-Gen) | Fern 0.9 m, 잎 11 장 | Fern Frond | 잎줄기 양쪽 작은 잎 16 쌍 (아래 1/3 에서 가장 길고 끝으로 짧게, 60° 앞으로, 깊게 갈라진 작은 갈래) |
| Oxeye Daisy (Next-Gen) | Flower 0.5 m, 꽃대 7 | Grass Blades (밑동 잎) | 흰 꽃잎 22 장 · 노란 꽃술 |
| Corn Poppy (Next-Gen) | Flower 0.6 m, 꽃대 6 | Grass Blades | 붉은 꽃잎 4 장 (넓게 겹침) · 검은 꽃술 |
| Cornflower (Next-Gen) | Flower 0.55 m, 꽃대 7 | Grass Blades | 파란 꽃잎 9 장 (끝 톱니) · 보랏빛 꽃술 |
| Hosta (Next-Gen) | Rosette, 잎 18 장 (바깥으로 펼쳐져 처짐) | Elliptic | 넓은 타원 잎 (잎 폭 = 잎 길이 값의 2 배) |

- 꽃 카드 (`TreeIsFlower` — 씨앗 칸 3) 는 잎 꼴과 상관없이 **꽃잎 식**: 가운데 꽃술 둘레로 꽃잎 N 장 (`gTreeFlowerColor.a` = 꽃잎 수), 장 수로 폭 (4 장 = 넓게 겹침, 20 장 넘게 = 가늘게 · 꽃술 크게), 끝 톱니.
  채널은 아틀라스와 같은 뜻 (along 0.22 아래 = 꽃술) 이라 32 의 꽃 색칠 그대로.
- 풀잎 · 고사리 꼴 (8 · 9) 은 32 의 예전 잎 색칠 (풀잎 나란한 잎맥 · 끝 마름) — SDF 가 아틀라스와 같은 채널 (r 잎맥에서, g 잎 안 자리, b 잎 번호 · 0 = 줄기) 을 돌려준다.
- 땅 식물 (본 없음) 의 넓은 잎은 사각 카드라 잎 폭 = 잎 길이 값 (`LeafLength`) × 2.
- 알파: 새 SDF 들은 화면 미분을 0.05 로 자른다 — 먼 값 (1e9) 이 섞인 쿼드에서 덮임이 정확히 0.5 로 반올림되어 `clip` 을 통과해 카드 가장자리에 점선이 보였다 (먼 값도 10 으로).

## 생성 (TreeGenerator — `TreeParams.Skeletal`)

- 가지 = Weber-Penn 단계 (줄기 · 1 · 2 · 3 차) 그대로, 가지마다 **본 체인** (줄기 3 ~ 8 본, 1 차 2 ~ 4, 2 차 1 ~ 2, 3 차 1).
  정점은 본 둘 (마디 앞 40 % 에서 앞 본과 섞음) 에 묶인다 — `TreeVertex.Wind` 칸을 다시 쓴다 (x · y 본 번호, z 첫 본 가중, w 잎 떨림 가중).
- 본마다 **매달린 것 전부**의 질량 · 바람 받는 넓이 · 질량 중심 · 압력 중심 (Unreal Dynamic Wind 와 같은 생각): 나무 밀도 700 kg/m³, 잎 0.25 kg/m², 잎끼리 가림 0.55.
  체인 고유 진동수 = 외팔보 식 `205 r / L² × √(나무 / 전체 질량)` (단계마다 범위), 휘는 한계 = 단계 한계 × 본 길이 / 체인 길이.
- 가지 밑동 부풂 (collar), 판근 (밑동 0.3 m 아래에서 시작 — 땅에 묻힘), 가지는 부모 안에서 시작해 이음매가 보이지 않는다.
- 잎 = 잎 하나하나 (6 정점 · 접힌 V, 잎맥 축으로 0.24 rad), 5 ~ 9 장 송이 (로제트) 로 가지 끝 쪽에. LOD1 은 3 장마다 1 장 × 1.55 크기.
  잎은 자기 난수 (`LR`) 를 쓴다 — 잎 수 · 크기를 바꿔도 가지 모양이 그대로.
- 가지 난수는 seed + 2 (Skeletal 만 — 새 규격이라 저장된 모양이 없다): seed 1 (기본) 이 둥근 수관 · 보이는 줄기의 고른 꼴.
- 참나무: 가지 2 169 · 잎 104 832 (순마다 52 장 · 0.17 m) · 본 2 341, LOD0 삼각형 627 k · LOD1 259 k. 생성 0.7 초 (Debug).

## 바람 (`Shaders/70. TreeWind.fx`, `TreeRenderer` 의 SimulateSkeletal)

| Unreal 5.9 Dynamic Wind | NOVA |
|---|---|
| 본마다 독립 스프링 (sway) + 잎 떨림 (flutter) | 본마다 스프링 · 감쇠 (반암시 오일러 하위 단계 `h ω < 0.35`), 잎 떨림은 정점 회전 |
| 본의 누적 질량 · 넓이 · 중심 | 생성기가 굽는다 (위) |
| 체인 따라 휘는 한계 | `MaxBend` — 넘으면 자름 |
| 공유 · 인스턴스 시뮬레이션 | 종마다 칸 32 개: 칸 0 = 지형 · PCG 가 같이, Tree 컴포넌트는 칸 1 ~ 31 (300 프레임 안 보이면 돌려받음) |
| 3 → 20 m/s 떨림 램프 | 같음 (풍속 m/s 의 램프) |
| WPO 대신 스키닝 | 정점 셰이더가 본 자세 (3×4) 로 |

- 힘 = 항력 `½ ρ A |v|^0.6 v` (잎이 바람에 눕는 만큼 제곱보다 약하게), 토크 = 압력 중심 × 힘 (축 성분 뺌). 돌풍 띠 + 본마다 난류.
- 버퍼는 엔진의 이식 규칙 그대로: 상태 · 자세 = `RWByteAddressBuffer`, 바인드 값 · 칸 바람 = `StructuredBuffer<float4>` (GL 에서 RWStructuredBuffer 가 깨진다).
- Inspector: Wind Speed (m/s) · Response · Stiffness · Gust · Leaf Flutter.

## 텍스처 없는 표면 (`44. TreeCommon.fx` · `32. InstancedBasic.fx`, `gTreeProc.x = 1`)

- **잎**: 참나무 잎 꼴 SDF (갈래 4 ~ 6 쌍), 잎자루, fwidth 앤티에일리어싱. 잎맥 · 곁맥 (갈래 끝으로), 잎마다 색 · 얼룩 · 가장자리와 끝이 누렇게 바램,
  앞면 (짙고 매끈) · 뒷면 (옅고 흐리며 잎맥이 도드라짐) 색 · 윤기, 투과 (잎맥은 덜), 잎맥 · 잔 울퉁불퉁 노멀.
- **수피** (물리 단위 m): 판 ~6.5 cm (보로노이, 두 겹 휘기), 골 반폭 0.7 ~ 1.4 cm · 깊이 2.5 cm, 판 30 % 에 잔 균열, 혹 · 벗겨짐 · 잔 얼룩,
  넓은 바램 얼룩 · 지의류 · 밑동 녹조 · 위를 향한 면 이끼, 가는 가지 (반지름 2.5 cm 아래) 는 판 없이 매끈하게. 경사 (m/m) 로 노멀 (길이 2.2 로 자름).

## 수피 테셀레이션 (LOD0 Skeletal 수피 — 본 패스 · 깊이 프리패스)

- 조절점 = 본 · 바람이 적용된 월드 자리, 나눔 = `60. Tessellation.fx` 의 TessFactors (1 m 에서 변 3 mm, 최대 32, 20 m 너머 1, 화면 밖 패치 버림 · 여유 5 cm).
- 변위 = 수피 높이 (m) 를 법선 쪽으로 — 골이 실제로 파여 줄기 윤곽이 울퉁불퉁하다. 반지름 2.5 cm 아래 가지는 나누지 않는다.
- 자리 계산은 `precise` + 거리 × 픽셀 각 (fwidth 없음) → 깊이 프리패스와 비트까지 같아 EQUAL 깊이 검사가 맞는다.
- 그린 뒤 Hull · Domain 셰이더를 푼다 (`ClearTessellationShaders` — Effects11 은 그 단계를 정하지 않는 패스가 풀지 않아, 남으면 뒤 그리기가 모두 버려져 화면이 검다).
- 그림자 패스는 나누지 않는다.

## 수관 빛 부피 (Crown Light — 잎 덩어리를 부피로)

SpeedTree · Unreal 의 숲 빛처럼 수관을 빛이 스며드는 부피로 본다. 그림자 맵은 해빛을 바로 가린 곳만 알려 주고, 잎 사이로 번진 빛과 하늘 가림은 모른다.

1. 생성기 (`BuildCrownVolume`, LOD0): 잎 넓이를 격자 (칸 최대 24, 땅까지) 에 삼선형으로 뿌려 잎 넓이 밀도 (m²/m³) → 소광 σ = 0.5 (구형 잎 각 분포 G) × 0.6 (송이 뭉침) × 밀도, 축마다 한 번 흐림.
2. 칸마다 48 방향 (피보나치 구) 으로 격자 밖까지 걸어 투과율 e^-τ → **SH L1** (half 4 개 = 칸당 8 바이트, 참나무 24 × 22 × 22 칸 = 93 KB, 굽기 ~0.1 초 (Debug, 병렬)).
   참나무 잎 자리 평균: 위 하늘 31 % 보임, 사방 투과 32 % (로그 `crown light volume`).
3. 정점 셰이더: 해 쪽 투과 `T(L) = c0 Y0 + c1 · Y1(L)`, 하늘 보임 `V(n) = c0 Y0 + ⅔ c1 · Y1(n)` (코사인 로브). 인스턴스 회전은 해 방향을 물체 공간으로 돌려서.
4. 조명 (`TreeLit`): 환경광 × `lerp(0.1, 1, V)` (수관 안 · 아래가 어둡다), 잎 사이로 번진 해빛 (다중 산란) = 해 × T(L) × (알베도 0.16 + 투과 0.14) —
   그림자 맵이 가린 안쪽 잎도 해 쪽은 밝은 녹색, 반대쪽은 어둡다. 바로 받는 해빛 · 그림자 · 역광 투과는 ShadeLit 그대로.
- Inspector > Leaves > **Crown Light (Volume)**: 1 = 계산 그대로, 0 = 끔 (0 ~ 1 은 가림을 옅게, 1 넘으면 번진 빛만 세게). 저장 `leaves.crownLight` (Skeletal 만).
- 예전 구 근사 AO (잎 정점 `Axis.w`) 는 Skeletal 에서 1 — 격자가 맡는다.
- 가림의 크기 나눔 (Unreal 과 같은 생각): **SSAO = GTAO** (Volume 의 Screen Space Ambient Occlusion, 기본 켬 — 나무도 깊이 프리패스로 들어간다, [SSAO](SSAO.md)) 는 cm ~ 0.5 m 의 맞닿은 곳 · 갈래,
  수관 빛 부피는 m 단위의 큰 가림 (수관 안 · 아래) — Unreal 의 SSAO/GTAO (작은) + Distance Field AO · Lumen (큰) 의 나눔과 같다.

## 빛줄기 (볼륨 안개)

Volume 의 **Fog > Volumetric Fog** 가 해 그림자 맵 (잎이 그린다) 을 따라 걸어, 수관 사이로 빛줄기가 생긴다 (HDRP Volumetric Fog · Unreal 의 Volumetric Fog 와 같은 역할).
나무를 보여 줄 때의 값 (예): Fog Attenuation Distance 300 m, Maximum Height 40 m, Anisotropy 0.75, Volumetric Multiplier 10, Distance 60 m, Quality High.

## 한계 · 다음 단계

- 먼 표현: 임포스터를 굽지 않는다 (텍스처 0 규칙) — 먼 거리는 아직 LOD1 메시. Nanite Foliage 의 복셀처럼 텍스처 없는 먼 표현이 다음 단계.
- 나무 움직임 벡터 (TAA · 모션 블러), 바람 방향마다 공유 시뮬레이션 + 가까운 나무 승격, 다른 종을 규격으로 옮기기, 상호작용 힘 (캐릭터 · 폭발), PVE 같은 편집기.
- 수관 빛 부피는 바인드 자세 (바람에 흔들린 잎도 제자리의 값) · 첫 방향광만. 땅 · 다른 물체의 하늘 가림에는 쓰지 않는다.
- OpenGL 의 `precise` 일치 (테셀레이션 깊이 EQUAL) 는 아직 확인하지 않았다.
