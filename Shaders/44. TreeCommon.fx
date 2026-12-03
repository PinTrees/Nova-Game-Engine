//=============================================================================
// 44. TreeCommon.fx  (NOVA 나무 공통 - InstancedBasic / BuildShadowMap / SsaoNormalDepth 에서 include)
//
// 텍스처 없이 수학식만으로 그리는 나무 (SpeedTree 처럼 절차적으로 만든 메시 + 절차적 셰이더)
//  - 수피: 세로 균열 높이 타일(실행 중에 굽는다) → 기울기로 법선, 위를 향한 면에 이끼 (값 노이즈)
//  - 잎: 카드 하나에 잎 여러 장을 거리 함수(SDF)로 실행 중에 텍스처로 한 번 구워 두고, 픽셀은 한 번 읽어 알파 컷
//    (픽셀마다 잎을 반복 계산하면 바늘잎처럼 잎이 많을 때 그림자 캐스케이드·깊이 패스까지 곱해져 매우 무겁다)
//  - 바람: Unreal/SpeedTree 처럼 계층 흔들림 (줄기 → 1차 가지 → 2차 가지 → 잎 떨림).
//          가지는 붙은 지점에서 부모의 흔들림 값을 물려받아 관절이 떨어지지 않는다
// 세 효과가 같은 TreeWorldPos 를 쓰므로 깊이 사전 패스·그림자·본 패스의 위치가 정확히 같다.
//
// 숲 (TreeRenderer.cpp): 같은 모양·색의 나무는 인스턴싱으로 한 번에 그린다 (정점 = 메시, 인스턴스 = 월드 행렬 + 값).
//  LOD: 가까이 = 전체 메시(LOD0), 중간 = 가지·잎 카드를 줄인 메시(LOD1), 멀리 = 8 방향에서 구운 빌보드(임포스터).
//  단계가 바뀌는 구간은 화면 디더로 두 단계를 섞는다 (Unity 의 LOD Cross Fade).
//=============================================================================

cbuffer cbTree
{
    float4 gTreeWind;          // xyz = 바람 방향(월드) * 세기(0~1), w = 시간(초)
    float4 gTreeWindParams;    // x = 줄기 흔들림(m, 높이 1 배 나무 기준), y = 가지 흔들림(m), z = 잎 떨림(m)
    float4 gTreeBarkColor;     // rgb = 수피 색(감마), a = 이끼 양
    float4 gTreeBarkParams;    // x = 골 깊이, y = 골 주파수(1/m), z = smoothness, w = 밝은 반점 양
    float4 gTreeMossColor;     // rgb = 이끼 색(감마)
    float4 gTreeLeafColor;     // rgb = 잎 색(감마), a = 색 변화
    float4 gTreeLeafColor2;    // rgb = 두 번째 잎 색(감마), a = 모양 (0 Broad, 1 Oval, 2 Needle)
    float4 gTreeLeafParams;    // x = 투과(뒤에서 비치는 빛), y = smoothness, z = 카드당 잎 수, w = 잎 길이(카드 비율)
    float4 gTreeImpostor;      // x = 프레임 수, y = 프레임 한 변(m, 물체 공간), z = 프레임 중심 높이(m), w = 알파 문턱
    float4 gTreeViewPos;       // 빌보드가 바라볼 곳: w = 0 이면 xyz = 위치(카메라/광원), w = 1 이면 xyz = 그쪽 방향(방향광)
    float4 gTreeFlowerColor;   // rgb = 꽃잎 색(감마), a = 1 이면 잎 아틀라스 칸 3 이 꽃
    float4 gTreeFlowerCenter;  // rgb = 꽃 가운데 (꽃술) 색(감마)
    float4 gTreeBarkPattern;   // x = 무늬 (0 균열만, 1 마디 고리, 2 세로 골, 3 잎자루 밑), y = 간격 (m) / 골 수 (둘레 1 m 당), z = 깊이
    float4 gTreeBarkPatternColor;   // rgb = 마디 · 골 마루 · 비늘 가장자리 색(감마)
    float4 gTreeLodRange;      // 셀째 그리기: x = 이 단계의 가까운 끝, y = 먼 끝 (카메라 거리 / 나무 크기), z · w = 가까운 · 먼 끝에서 섞는 띠 폭
    float4 gTreeLodEye;        // xyz = LOD 를 재는 카메라, w = 0 CPU 가 고른 값 (인스턴스 Extra.zw), 1 정점 셰이더가 거리로 (디더 섞기), 2 그림자 (한 단계, 섞지 않음)
    float4 gTreePhoto;         // 수피 사진 (텍스처 팩): x 1 = 쓴다, y 1 / 한 장 크기 (m), z 노멀 세기, w 종 색으로 물들이는 양
    float4 gTreePhotoTint;     // rgb = 종의 수피 색 ÷ 사진 평균 색 (선형)
    float4 gTreeSkin;          // Skeletal (차세대 규격): x 1 = 본으로 (0 = 바인드 자세 · 예전 바람), y = 본 수, z = 잎 떨림 (m), w = 풍속 (m/s)
    float4 gTreeProc;          // 텍스처 없는 잎 · 수피 (Skeletal): x 1 = 식, y 수피 꼴 (TreeDesc::ProcBark), z 잎 꼴 (TreeParams::ProcLeaf), w 소나무 주황 껍질이 시작하는 높이 (m)
    float4 gTreeCrownMin;      // 수관 빛 부피 (Skeletal): xyz 물체 공간 격자 시작, w 1 / 칸 크기 (0 = 격자 없음)
    float4 gTreeCrownDims;     // xyz 칸 수, w 다중 산란 세기
};

// 인스턴스 (나무 한 그루): 월드 행렬 + x = 색 변화(0.5 = 그대로), y = 바람 위상, z = LOD 섞기 문턱, w = 섞기 쪽(0 나가는 단계, 1 들어오는 단계)
struct TreeInstanceIn
{
    row_major float4x4 World : WORLD;
    float4 Extra : INSTANCE;
};

struct TreeVertexIn
{
    float3 PosL : POSITION;
    float3 NormalL : NORMAL;
    float2 UV : TEXCOORD;      // 수피: (둘레 0~1, 길이 m) / 잎: 카드 (0~1, 0~1), y = 0 이 잔가지 쪽
    float4 Wind : WIND;        // x = 줄기 가중(높이²), y = 1차 가지 가중, z = 2차 가지 가중, w = 잎 떨림 가중
    float4 Axis : AXIS;        // xyz = 가지 방향(수피) / 카드 위쪽(잎), w = AO
    float4 Phase : PHASE;      // x, y = 1차 · 2차 가지 위상 (0~1), z = 잎 무늬 시드, w = 가지 밑동 반지름(수피)
};

static const float kTreeTau = 6.2831853f;

// ---------------------------------------------------------------- 바람
float3 TreeWindOffset(TreeVertexIn v, float3 normalW, float ph, float heightScale)
{
    const float t = gTreeWind.w;
    const float strength = length(gTreeWind.xyz);
    const float3 dir = strength > 0.0001f ? gTreeWind.xyz / strength : float3(1.0f, 0.0f, 0.0f);
    const float3 side = float3(-dir.z, 0.0f, dir.x);

    // 줄기: 바람 쪽으로 기운 채 돌풍(두 사인의 곱)에 따라 천천히 흔들린다
    const float gust = 0.65f + 0.35f * sin(t * 0.73f + ph) * sin(t * 1.37f + ph * 2.1f);
    float3 offset = dir * (strength * gTreeWindParams.x * heightScale * v.Wind.x * (gust + 0.25f * sin(t * 1.9f + ph)));

    // 1차 가지: 가지마다 위상이 다른 흔들림 (바람 방향 + 옆 + 위아래)
    const float p1 = v.Phase.x * kTreeTau;
    const float b1 = sin(t * 2.1f + p1) * 0.6f + sin(t * 3.7f + p1 * 1.7f) * 0.4f;
    offset += (dir * (0.6f + 0.4f * b1) + side * (b1 * 0.5f) + float3(0.0f, b1 * 0.35f, 0.0f)) * (strength * gTreeWindParams.y * v.Wind.y);

    // 2차 가지 (잔가지): 더 빠르게
    const float p2 = v.Phase.y * kTreeTau;
    const float b2 = sin(t * 3.9f + p2) * 0.7f + sin(t * 6.3f + p2 * 1.3f) * 0.3f;
    offset += (side * b2 + float3(0.0f, b2 * 0.5f, 0.0f) + dir * 0.4f) * (strength * gTreeWindParams.y * 0.6f * v.Wind.z);

    // 잎 떨림: 법선 방향 고주파
    offset += normalW * (sin(t * 11.0f + p2 * 13.0f + v.PosL.y * 2.0f) * strength * gTreeWindParams.z * v.Wind.w);
    return offset;
}

// ---------------------------------------------------------------- 본 (Skeletal — 70. TreeWind.fx 가 매 프레임 쓴 자세)
// 본 하나 = float4 세 칸 (3x4 행렬의 행: 지금 = (dot(r0, p1), dot(r1, p1), dot(r2, p1)), p1 = (바인드 위치, 1)) — 나무 물체 공간.
//  인스턴스의 시뮬레이션 칸 = Extra.y (TreeRenderer 가 Tree 컴포넌트마다 칸을 준다), 본 번호 = 칸 × 본 수 + 정점 Wind.x · y
ByteAddressBuffer gTreeBonePose;

// ---------------------------------------------------------------- 수관 빛 부피 (Skeletal — TreeGenerator 의 BuildCrownVolume)
//  칸마다 사방 투과율 e^-τ 의 SH L1 (half 4 개: c0, c1 xyz) — 잎 덩어리를 부피로 본다 (SpeedTree · Unreal 의 숲 빛처럼).
//  정점마다 읽는다 (칸 ~0.6 m 라 정점이면 충분): x = 해 쪽 투과 T(L) (잎 사이로 번진 빛), y = 하늘 보임 V(n) (코사인 가중 반구)
ByteAddressBuffer gTreeCrown;

float4 TreeCrownCell(uint index)
{
    const uint2 r = gTreeCrown.Load2(index * 8u);
    return float4(f16tof32(r.x), f16tof32(r.x >> 16), f16tof32(r.y), f16tof32(r.y >> 16));
}

// 물체 공간 점의 투과 SH (칸 가운데 사이 삼선형, 격자 밖은 가장자리 칸 = 잎 없는 칸)
float4 TreeCrownSH(float3 posL)
{
    const float3 dims = gTreeCrownDims.xyz;
    const float3 g = clamp((posL - gTreeCrownMin.xyz) * gTreeCrownMin.w - 0.5f, 0.0f, dims - 1.0f);
    const float3 i0 = min(floor(g), dims - 2.0f);
    const float3 f = g - i0;
    const uint sy = (uint)dims.x, sz = (uint)(dims.x * dims.y);
    const uint b = (uint)i0.x + (uint)i0.y * sy + (uint)i0.z * sz;
    const float4 c00 = lerp(TreeCrownCell(b), TreeCrownCell(b + 1u), f.x);
    const float4 c10 = lerp(TreeCrownCell(b + sy), TreeCrownCell(b + sy + 1u), f.x);
    const float4 c01 = lerp(TreeCrownCell(b + sz), TreeCrownCell(b + sz + 1u), f.x);
    const float4 c11 = lerp(TreeCrownCell(b + sz + sy), TreeCrownCell(b + sz + sy + 1u), f.x);
    return lerp(lerp(c00, c10, f.y), lerp(c01, c11, f.y), f.z);
}

// sunL · normalL: 물체 공간 단위 벡터 (빛이 오는 쪽 · 면 법선). 격자가 없으면 (1, 1)
float2 TreeCrownLight(float3 posL, float3 normalL, float3 sunL)
{
    float2 r = float2(1.0f, 1.0f);
    if (gTreeCrownMin.w > 0.0f)
    {
        const float4 sh = TreeCrownSH(posL);
        const float y0 = sh.x * 0.282095f;
        r.x = saturate(y0 + 0.488603f * dot(sh.yzw, sunL));
        r.y = saturate(y0 + 0.325735f * dot(sh.yzw, normalL));   // 2/3 × 0.488603 (코사인 로브)
    }
    return r;
}

#ifdef NOVA_TREE_LIT
// 본 패스 (32): 첫 방향광이 오는 쪽을 인스턴스 물체 공간으로 (월드 행렬 행 = 물체 축 → 그 축에 내린 성분, 크기는 지운다)
float2 TreeCrownLightInstance(float3 posL, float3 normalL, float4x4 world)
{
    float2 r = float2(1.0f, 1.0f);
    if (gTreeCrownMin.w > 0.0f)
    {
        const float3 sunW = gDirLightCount > 0 ? -gDirLights[0].Direction : float3(0.0f, 1.0f, 0.0f);
        const float3 sunL = mul((float3x3)world, sunW);
        const float3 nL = normalL;
        r = TreeCrownLight(posL, nL * rsqrt(max(dot(nL, nL), 1e-8f)), sunL * rsqrt(max(dot(sunL, sunL), 1e-8f)));
    }
    return r;
}
#endif

void TreeBoneRows(uint bone, out float4 r0, out float4 r1, out float4 r2)
{
    const uint at = bone * 48u;
    r0 = asfloat(gTreeBonePose.Load4(at));
    r1 = asfloat(gTreeBonePose.Load4(at + 16u));
    r2 = asfloat(gTreeBonePose.Load4(at + 32u));
}

// 두 본을 Wind.z 로 섞은 자세 (관절 근처가 부드럽게 휜다). dirs: 법선 · 축을 같은 회전으로
float3 TreeSkin(TreeVertexIn v, float slot, inout float3 normalL, inout float3 axisL)
{
    const uint first = (uint)(slot + 0.5f) * (uint)(gTreeSkin.y + 0.5f);
    float4 a0, a1, a2, b0, b1, b2;
    TreeBoneRows(first + (uint)(v.Wind.x + 0.5f), a0, a1, a2);
    TreeBoneRows(first + (uint)(v.Wind.y + 0.5f), b0, b1, b2);
    const float w = v.Wind.z;
    const float4 r0 = a0 * w + b0 * (1.0f - w), r1 = a1 * w + b1 * (1.0f - w), r2 = a2 * w + b2 * (1.0f - w);
    const float4 p1 = float4(v.PosL, 1.0f);
    normalL = float3(dot(r0.xyz, normalL), dot(r1.xyz, normalL), dot(r2.xyz, normalL));
    axisL = float3(dot(r0.xyz, axisL), dot(r1.xyz, axisL), dot(r2.xyz, axisL));
    return float3(dot(r0, p1), dot(r1, p1), dot(r2, p1));
}

// Skeletal 위치 (물체 공간): 본 자세 + 잎 떨림 (잎 끝일수록, 바람이 셀수록 빠르고 크게 — 상태 없는 고주파)
float3 TreeSkeletalPosL(TreeVertexIn v, TreeInstanceIn inst, out float3 normalL, out float3 axisL)
{
    normalL = v.NormalL;
    axisL = v.Axis.xyz;
    float3 posL = v.PosL;
    if (gTreeSkin.x > 0.5f)
    {
        posL = TreeSkin(v, inst.Extra.y, normalL, axisL);
        const float speed = gTreeSkin.w;
        const float t = gTreeWind.w;
        const float ph = v.Phase.z * 61.7f;
        const float f = 7.0f + speed * 0.9f;
        const float amp = gTreeSkin.z * saturate(speed / 8.0f) * v.Wind.w;
        posL += normalize(normalL) * (amp * (sin(t * f + ph) * 0.7f + sin(t * f * 1.73f + ph * 1.9f) * 0.3f));
    }
    return posL;
}

// 바람이 적용된 월드 위치 (세 효과가 모두 이 함수를 쓴다). 나무는 Y 축 회전 + 크기라 법선은 월드 3x3 로 충분
//  Skeletal: 본 자세 (GPU 동역학) 로, 아니면 예전 계층 흔들림 (정점 무게 · 사인)
float3 TreeWorldPosAxis(TreeVertexIn v, TreeInstanceIn inst, out float3 normalW, out float3 axisW)
{
    float3 posW;
    if (gTreeSkin.y > 0.5f)
    {
        float3 normalL, axisL;
        const float3 posL = TreeSkeletalPosL(v, inst, normalL, axisL);
        normalW = normalize(mul(normalL, (float3x3) inst.World));
        axisW = normalize(mul(axisL, (float3x3) inst.World));
        posW = mul(float4(posL, 1.0f), inst.World).xyz;
    }
    else
    {
        normalW = normalize(mul(v.NormalL, (float3x3) inst.World));
        axisW = normalize(mul(v.Axis.xyz, (float3x3) inst.World));
        posW = mul(float4(v.PosL, 1.0f), inst.World).xyz + TreeWindOffset(v, normalW, inst.Extra.y * kTreeTau, length(inst.World[1].xyz));
    }
    return posW;
}

float3 TreeWorldPos(TreeVertexIn v, TreeInstanceIn inst, out float3 normalW)
{
    float3 axisW;
    return TreeWorldPosAxis(v, inst, normalW, axisW);
}

// ---------------------------------------------------------------- LOD 고르기 (셀째 그리기 — PCG 셀의 풀 · 꽃 · 덤불 수만 그루)
// CPU 는 셀 단위로 걸치는 단계만 그리고, 인스턴스마다 이 단계인지 · 디더 문턱은 여기서 (CPU 경로와 같은 경계 · 띠).
//  false = 이 단계가 아님 → 정점을 클립 공간 밖으로 (삼각형이 버려진다). fade = (문턱, 쪽) — TreeLodClip 이 쓴다
static const float4 kTreeCulledPos = float4(2.0f, 2.0f, 2.0f, 1.0f);

bool TreeLodSelect(TreeInstanceIn inst, out float2 fade)
{
    fade = inst.Extra.zw;
    if (gTreeLodEye.w < 0.5f)
        return true;
    const float d = distance(gTreeLodEye.xyz, inst.World[3].xyz) / max(length(inst.World[1].xyz), 0.05f);
    const float lo = gTreeLodRange.x, hi = gTreeLodRange.y, bl = gTreeLodRange.z, bh = gTreeLodRange.w;
    fade = float2(0.0f, 0.0f);
    if (gTreeLodEye.w > 1.5f)
        return d >= lo && d < hi;
    if (d < lo - bl * 0.5f || d >= hi + bh * 0.5f)
        return false;
    if (bl > 0.0f && d < lo + bl * 0.5f)
        fade = float2((d - (lo - bl * 0.5f)) / bl, 1.0f);       // 들어오는 단계
    else if (bh > 0.0f && d > hi - bh * 0.5f)
        fade = float2((d - (hi - bh * 0.5f)) / bh, 0.0f);       // 나가는 단계 (마지막 단계면 사라짐)
    return true;
}

// ---------------------------------------------------------------- LOD 섞기 (화면 디더)
float TreeDither(float2 pixel)
{
    return frac(52.9829189f * frac(dot(floor(pixel), float2(0.06711056f, 0.00583715f))));
}

// fade = (문턱, 쪽). 나가는 단계는 디더 >= 문턱, 들어오는 단계는 디더 < 문턱 인 픽셀만 → 두 단계가 겹치지 않고 나뉜다
void TreeLodClip(float2 pixel, float2 fade)
{
    const float d = TreeDither(pixel);
    clip(fade.y < 0.5f ? d - fade.x : fade.x - d - 0.0001f);
}

// ---------------------------------------------------------------- 임포스터 (빌보드)
// 구운 아틀라스: 가로로 프레임 N 개. gTreeImpostorAlbedo rgb = 알베도(감마), a = 덮임 / gTreeImpostorNormal rgb = 물체 공간 법선, a = AO
Texture2D gTreeImpostorAlbedo;
Texture2D gTreeImpostorNormal;

SamplerState samTreeImpostor
{
    Filter = MIN_MAG_MIP_LINEAR;
    AddressU = CLAMP;
    AddressV = CLAMP;
};

struct TreeImpostorGeom
{
    float3 PosW;
    float2 UV;      // 아틀라스
    float3 AxisX;   // 물체 X, Z 축 (월드, 정규화) → 구운 법선을 월드로
    float3 AxisZ;
};

// vid 0~5 (삼각형 둘) → 빌보드 꼭짓점. 바라볼 방향(gTreeViewPos)에 가장 가까운 프레임을 고르고, 세로축(Y) 기준으로 돌린다
TreeImpostorGeom TreeImpostorVertex(uint vid, TreeInstanceIn inst)
{
    const float2 corners[6] = { float2(-1, -1), float2(-1, 1), float2(1, 1), float2(-1, -1), float2(1, 1), float2(1, -1) };
    const float2 c = corners[vid];
    const float3 center = inst.World[3].xyz;
    const float scaleXZ = length(inst.World[0].xyz);
    const float scaleY = length(inst.World[1].xyz);
    const float3 ax = inst.World[0].xyz / max(scaleXZ, 1e-5f);
    const float3 az = inst.World[2].xyz / max(length(inst.World[2].xyz), 1e-5f);

    float3 toView = gTreeViewPos.w > 0.5f ? gTreeViewPos.xyz : gTreeViewPos.xyz - center;
    toView.y = 0.0f;
    toView = dot(toView, toView) > 1e-8f ? normalize(toView) : az;

    // 물체 공간 방위 (0 = 물체 +Z 쪽에서 봄) → 가까운 프레임
    const float frames = gTreeImpostor.x;
    const float azimuth = atan2(dot(toView, ax), dot(toView, az));
    float frame = round(azimuth / (kTreeTau / frames));
    frame = frame - frames * floor(frame / frames);

    // 화면 오른쪽 = cross(위, 앞) (앞 = 보는 쪽 → 나무)
    const float3 right = normalize(cross(float3(0, 1, 0), -toView));
    const float halfSize = gTreeImpostor.y * 0.5f;

    TreeImpostorGeom g;
    g.PosW = center + right * (c.x * halfSize * scaleXZ) + float3(0, 1, 0) * ((gTreeImpostor.z + c.y * halfSize) * scaleY);
    g.UV = float2((frame + c.x * 0.5f + 0.5f) / frames, 0.5f - c.y * 0.5f);
    g.AxisX = ax;
    g.AxisZ = az;
    return g;
}

float3 TreeImpostorNormalW(float3 packed, float3 ax, float3 az)
{
    const float3 n = packed * 2.0f - 1.0f;
    return normalize(ax * n.x + float3(0, 1, 0) * n.y + az * n.z);
}

// ---------------------------------------------------------------- 식 범프 (텍스처 없이 높이 식 → 법선)
// 표면 기울기 (Mikkelsen 2020): 화면 미분으로 스칼라 f 의 표면 위 월드 기울기 (1/m). 탄젠트 · UV 축이 필요 없다 —
//  잎 카드 안에서 잎마다 방향이 다른 잎맥, 수피 무늬를 같은 식으로. 픽셀 셰이더에서만 (ddx · ddy)
float3 TreeSurfGrad(float3 posW, float3 N, float f)
{
    const float3 dpdx = ddx(posW), dpdy = ddy(posW);
    const float3 r1 = cross(dpdy, N), r2 = cross(N, dpdx);
    const float det = dot(dpdx, r1);
    const float s = abs(det) > 1e-14f ? 1.0f / det : 0.0f;
    return (ddx(f) * r1 + ddy(f) * r2) * s;
}

// ---------------------------------------------------------------- 노이즈
float TreeHash11(float n)
{
    return frac(sin(n * 12.9898f) * 43758.5453f);
}

float TreeHash13(float3 p)
{
    p = frac(p * 0.1031f);
    p += dot(p, p.zyx + 31.32f);
    return frac((p.x + p.y) * p.z);
}

float TreeValueNoise(float3 p)
{
    const float3 i = floor(p);
    const float3 f = frac(p);
    const float3 u = f * f * (3.0f - 2.0f * f);
    const float a = TreeHash13(i + float3(0, 0, 0)), b = TreeHash13(i + float3(1, 0, 0));
    const float c = TreeHash13(i + float3(0, 1, 0)), d = TreeHash13(i + float3(1, 1, 0));
    const float e = TreeHash13(i + float3(0, 0, 1)), g = TreeHash13(i + float3(1, 0, 1));
    const float h = TreeHash13(i + float3(0, 1, 1)), k = TreeHash13(i + float3(1, 1, 1));
    return lerp(lerp(lerp(a, b, u.x), lerp(c, d, u.x), u.y), lerp(lerp(e, g, u.x), lerp(h, k, u.x), u.y), u.z);
}

// ---------------------------------------------------------------- 수피
// ---------------------------------------------------------------- 구운 텍스처 (TreeTextures.cpp 가 실행 중에 식으로 만든다)
// 잎 아틀라스 (2x2 변형): r = 잎맥에서 거리(±, 0.5 = 가운데), g = 잎 안 위치(0 꼭지 → 1 끝), b = 잎 번호(0 = 잔가지), a = 덮임
Texture2D gTreeLeafTex;
// 수피 타일 (가로·세로 kBarkCells = 8 칸): rg = 기울기 / 16 + 0.5 (칸 단위), b = 높이
Texture2D gTreeBarkTex;
static const float kTreeBarkCells = 8.0f;
// 수피 사진 (텍스처 팩 bark/…): 색 (감마) · DirectX 노멀
Texture2D gTreePhotoColor;
Texture2D gTreePhotoNormal;

SamplerState samTreeLeaf
{
    Filter = ANISOTROPIC;
    MaxAnisotropy = 8;
    AddressU = CLAMP;
    AddressV = CLAMP;
};

SamplerState samTreeBark
{
    Filter = ANISOTROPIC;
    MaxAnisotropy = 8;
    AddressU = WRAP;
    AddressV = WRAP;
};

// 꽃 카드인가 (아틀라스 칸 3 + 꽃이 있는 종 — gTreeFlowerColor.a = 꽃잎 수)
bool TreeIsFlower(float seed)
{
    return gTreeFlowerColor.a > 0.5f && floor(frac(seed) * 4.0f) > 2.5f;
}

// ---------------------------------------------------------------- 텍스처 없는 잎 (Skeletal — 카드 하나 = 잎 하나)
// 잎몸 반폭 (카드 폭 비율, 0 ~ 0.5): t = 잎몸 안 위치 (0 밑동 → 1 끝), side = -1 왼쪽 / 1 오른쪽 (갈래가 조금 어긋나게)
float TreeLeafHalfWidth(float t, int shape, float seed, float side)
{
    t = saturate(t);
    // 기본 윤곽: 끝 쪽이 넓은 거꿀달걀꼴 (끝은 둥글게 닫힌다)
    const float obovate = 0.46f * pow(saturate(sin(3.14159265f * pow(t, 0.75f))), 0.75f);
    if (shape == 6)
    {
        // Lobed (참나무): 둥근 갈래 4 ~ 6 쌍, 깊고 좁은 결각. 밑동 · 끝은 갈래가 얕다
        const float lobes = 4.0f + floor(frac(seed * 13.7f) * 2.99f);
        const float phase = frac(seed * 5.3f) * 0.3f + side * 0.06f;
        const float wave = 0.5f + 0.5f * cos(6.2831853f * (t * lobes + phase));
        const float depth = 0.55f * smoothstep(0.04f, 0.28f, t) * (1.0f - 0.6f * smoothstep(0.8f, 1.0f, t));
        return obovate * (1.0f - depth * pow(wave, 6.0f));
    }
    if (shape == 2)
        return 0.06f * pow(saturate(sin(3.14159265f * t)), 0.4f);                       // Needle
    if (shape == 5)
        return 0.48f * sqrt(saturate(sin(3.14159265f * t)));                             // Round
    if (shape == 1)
        return 0.40f * pow(saturate(sin(3.14159265f * t)), 0.8f);                        // Oval
    return 0.44f * pow(saturate(sin(3.14159265f * pow(t, 1.25f))), 0.7f);                // Broad (달걀꼴)
}

// 잎 꼴 (TreeParams::ProcLeaf — gTreeProc.z): 0 참나무, 1 너도밤, 2 자작, 3 단풍, 4 소나무 바늘잎, 5 가문비 바늘잎, 6 타원 (회양목 · 만병초), 7 개암,
//  8 풀잎 묶음, 9 고사리 잎 (땅 식물 — 정사각 카드). 꽃 카드 (TreeIsFlower) 는 꼴과 상관없이 꽃잎
//  카드 비율 (폭 / 길이) 은 생성기 (TreeGenerator 의 AddLeaves… · EmitLeafSkeletal) 와 같게: 단풍 1.0, 소나무 0.9, 가문비 0.42
int TreeLeafStyle()
{
    return (int)(gTreeProc.z + 0.5f);
}

// 넓은 잎 (참나무 · 너도밤 · 자작) 의 잎몸 반폭 (카드 폭 비율, 0 ~ 0.5)
float TreeProcLeafHalfWidth(float t, int style, int shape, float seed, float side)
{
    float hw;
    if (style == 1)
    {
        // 너도밤: 타원 달걀꼴 (끝이 뾰족), 가장자리가 곁맥 끝마다 잔물결
        const float base = 0.47f * pow(saturate(sin(3.14159265f * pow(t, 0.85f))), 0.85f);
        hw = base * (1.0f - 0.045f * (0.5f + 0.5f * cos(6.2831853f * (t * 8.0f + side * 0.12f))) * smoothstep(0.1f, 0.3f, t));
    }
    else if (style == 2)
    {
        // 자작: 세모 · 마름모꼴 — 밑동 쪽 30 % 에서 가장 넓고 끝이 길게 뾰족, 겹톱니 (큰 톱니 사이 작은 톱니, 끝 쪽을 향한다)
        const float shapeW = t < 0.3f ? lerp(0.55f, 1.0f, smoothstep(0.0f, 0.3f, t)) : pow(saturate(1.0f - (t - 0.3f) / 0.7f), 1.25f);
        const float teeth = (0.06f * frac(t * 22.0f + side * 0.3f) + 0.05f * frac(t * 11.0f + side * 0.3f)) * smoothstep(0.04f, 0.14f, t) * (1.0f - smoothstep(0.88f, 1.0f, t));
        hw = 0.48f * shapeW * (1.0f - teeth);
    }
    else if (style == 6)
    {
        // 타원 (회양목 · 만병초): 가장자리가 매끈하고 양 끝이 둥글게 좁아진다 (끝이 조금 더 뾰족)
        hw = 0.47f * pow(saturate(sin(3.14159265f * pow(t, 0.92f))), 0.62f);
    }
    else if (style == 7)
    {
        // 개암: 둥근 잎 — 밑이 심장꼴로 넓게 시작해 40 % 에서 가장 넓고, 끝은 짧게 뾰족, 겹톱니
        const float roundW = pow(saturate(sin(3.14159265f * pow(t, 0.8f))), 0.5f) * (1.0f - 0.45f * smoothstep(0.78f, 1.0f, t));
        const float teeth = (0.035f * frac(t * 26.0f + side * 0.3f) + 0.03f * frac(t * 13.0f + side * 0.3f)) * smoothstep(0.03f, 0.1f, t) * (1.0f - smoothstep(0.9f, 1.0f, t));
        hw = 0.49f * roundW * (1.0f - teeth);
    }
    else
        hw = TreeLeafHalfWidth(t, shape, seed, side);   // 참나무 (갈래 잎)
    return hw;
}

// 단풍 잎몸 반지름 (카드 길이 비율): 잎몸 가운데에서 각 θ (0 = 잎 끝 쪽) — 큰 갈래 다섯 (0 · ±58° · ±116°), 갈래 끝이 뾰족하고
//  갈래마다 큰 톱니 한 쌍, 잎자루 쪽 (150° 넘게) 은 심장꼴로 패인다
float TreeMapleRadius(float theta, float seed)
{
    const float a = abs(theta);
    const float k = clamp(round(a / 1.0123f), 0.0f, 2.0f);
    const float d = abs(a - k * 1.0123f);                                      // 가까운 갈래 축까지 각 (라디안)
    const float R = (k < 0.5f ? 0.5f : (k < 1.5f ? 0.46f : 0.3f)) * (0.95f + 0.1f * frac(seed * 9.1f + k * 0.37f));
    float r = R * (0.38f + 0.62f * pow(saturate(1.0f - d / 0.5061f), 1.7f));  // 축 = 갈래 끝, 29° 사이 = 결각
    r += R * 0.09f * pow(saturate(1.0f - abs(d - 0.22f) / 0.07f), 2.0f);      // 큰 톱니
    return r * (1.0f - 0.85f * smoothstep(2.35f, 2.85f, a));
}

// 반환 (아틀라스와 같은 뜻): r = 잎맥에서 거리 (±, 0.5 = 가운데), g = 잎 안 위치 (0 꼭지 → 1 끝 · 단풍은 가운데 → 가장자리), b = 0 잎자루 · 잎집 · 잔가지 / 1 잎몸, a = 덮임
float4 TreeMapleLeaf(float2 uv, float seed)
{
    const float2 p = float2(uv.x - 0.5f, uv.y);
    const float kPetiole = 0.3f, cy = 0.47f;                                   // 잎자루 (카드의 30 %) · 잎몸 가운데
    const float2 cp = p - float2(0.0f, cy);
    const float rr = TreeMapleRadius(atan2(cp.x, cp.y), seed);
    const float rad = length(cp);
    const float blade = rad - rr;
    const float pet = max(abs(p.x) - (0.011f + 0.006f * saturate((kPetiole - p.y) / kPetiole)), max(-p.y, p.y - (cy - 0.04f)));
    const bool isPet = pet < blade;
    const float px = max(fwidth(p.x), fwidth(p.y));
    const float d = min(blade, pet) - 0.35f * px;   // 멀면 반 픽셀쯤 두껍게 (작은 잎이 알파 자르기에서 사라지지 않게)
    const float a = saturate(0.5f - d / clamp(fwidth(d), 1e-4f, 0.05f));
    return float4(0.5f + 0.5f * clamp(p.x / 0.5f, -1.0f, 1.0f), isPet ? 0.0f : saturate(rad / max(rr, 1e-3f)), isPet ? 0.0f : 1.0f, a);
}

// 소나무 바늘잎 다발: 카드 밑동 가운데 (잎집) 에서 부채꼴로 바늘잎 12 개 (±35°, 길이 80 ~ 100 %). 끝으로 가늘고,
//  멀어서 바늘잎이 픽셀보다 가늘면 픽셀 반 폭으로 (알파 자르기에서 사라져 나무가 앙상해지지 않게 — 덮인 몫이 그대로)
float4 TreePineNeedles(float2 uv, float seed)
{
    const float kAspect = 0.9f;
    const float2 p = float2((uv.x - 0.5f) * kAspect, uv.y);                    // 카드 길이 = 1 인 같은 비율
    const float px = max(max(fwidth(p.x), fwidth(p.y)), 1e-5f);
    float best = 10.0f, along = 0.0f, across = 0.0f;
    [unroll]
    for (int i = 0; i < 12; ++i)
    {
        const float h = frac(seed * 17.3f + i * 0.618034f);
        const float ang = (i / 11.0f - 0.5f) * 1.2f + (h - 0.5f) * 0.12f;        // ±35°
        const float len = 0.8f + 0.2f * frac(h * 7.1f);
        const float2 dir = float2(sin(ang), cos(ang));
        const float2 o = float2(0.0f, 0.04f);
        const float s = clamp(dot(p - o, dir), 0.0f, len);
        const float2 q = p - o - dir * s;
        const float w = max(0.009f * saturate((len - s) / 0.08f + 0.15f), px * 0.55f);
        const float dd = length(q) - w;
        if (dd < best)
        {
            best = dd;
            along = s / len;
            across = dot(q, float2(dir.y, -dir.x)) / max(w, 1e-4f);
        }
    }
    // 잎집 (밑동의 갈색 작은 덩이)
    const float sheath = length((p - float2(0.0f, 0.03f)) / float2(0.014f, 0.035f)) - 1.0f;
    const bool isSheath = sheath * 0.014f < best;
    const float d = min(best, sheath * 0.014f);
    const float a = saturate(0.5f - d / clamp(fwidth(d), 1e-4f, 0.05f));
    return float4(0.5f + 0.5f * clamp(across, -1.0f, 1.0f), along, isSheath ? 0.0f : 1.0f, a);
}

// 가문비 바늘잎 빗: 카드 가운데 = 잔가지 (반폭 0.02), 양쪽에 앞으로 49° 비스듬한 바늘잎 (간격 4.5 %, 한쪽은 반 간격 어긋남, 길이 ~17 %)
float4 TreeSpruceNeedles(float2 uv, float seed)
{
    const float kAspect = 0.42f;
    const float2 p = float2((uv.x - 0.5f) * kAspect, uv.y);
    const float px = max(max(fwidth(p.x), fwidth(p.y)), 1e-5f);
    const float ax = abs(p.x);
    const float side = p.x < 0.0f ? -1.0f : 1.0f;
    const float r0 = 0.02f, spacing = 0.045f;
    const float2 dir = float2(0.7547f, 0.6561f);                               // 바깥 · 앞 (49°)
    const float offs = side > 0.0f ? 0.0f : 0.5f;
    const float y0 = p.y - (ax - r0) * (dir.y / dir.x);                        // 이 점을 지나는 바늘잎이 잔가지에서 시작하는 높이
    const float i0 = round(y0 / spacing - offs);
    float best = 10.0f, along = 0.0f, across = 0.0f;
    [unroll]
    for (int k = -1; k <= 1; ++k)
    {
        const float i = i0 + k;
        const float yi = (i + offs) * spacing;
        const float hk = frac(sin(i * 12.9898f + seed * 78.233f + side * 4.1f) * 43758.5453f);
        const float len = 0.17f * (0.8f + 0.3f * hk) * step(-0.01f, yi) * step(yi, 1.0f);
        const float2 o = float2(r0, yi);
        const float2 pq = float2(ax, p.y) - o;
        const float s = clamp(dot(pq, dir), 0.0f, len);
        const float2 q = pq - dir * s;
        const float w = max(0.007f * saturate((len - s) / 0.03f + 0.2f), px * 0.55f);
        const float dd = len > 0.0f ? length(q) - w : 10.0f;
        if (dd < best)
        {
            best = dd;
            along = s / max(len, 1e-4f);
            across = dot(q, float2(dir.y, -dir.x)) / max(w, 1e-4f);
        }
    }
    // 가운데 잔가지 (수피 색)
    const float twig = max(ax - r0, max(-p.y, p.y - 1.0f));
    const bool isTwig = twig < best;
    const float d = min(best, twig);
    const float a = saturate(0.5f - d / clamp(fwidth(d), 1e-4f, 0.05f));
    return float4(0.5f + 0.5f * clamp(across, -1.0f, 1.0f), along, isTwig ? 0.0f : 1.0f, a);
}

// ---- 땅 식물 (텍스처 없음 — 카드는 정사각, 예전 풀 · 고사리 · 꽃 꼴의 카드 그대로): 풀잎 묶음 · 고사리 잎 · 꽃잎
// 풀잎 묶음 (gTreeLeafParams.z 장): 밑동 가운데 둘레에서 위로, 조금씩 기울고 휘며 끝으로 뾰족. 폭 = 잎 길이 값 (LeafLength) 의 비율.
//  잎마다 높이 70 ~ 100 %. 멀면 잎을 픽셀 반 폭으로 (가는 풀잎이 알파 자르기에서 사라지지 않게)
float4 TreeGrassBlades(float2 uv, float seed)
{
    const int count = clamp((int)(gTreeLeafParams.z + 0.5f), 1, 16);
    const float hw0 = 0.04f * saturate(gTreeLeafParams.w / 0.3f);
    const float px = max(max(fwidth(uv.x), fwidth(uv.y)), 1e-5f);
    float best = 10.0f, along = 0.0f, across = 0.0f, index = 0.0f;
    [loop]
    for (int i = 0; i < count; ++i)
    {
        const float h = frac(seed * 13.1f + i * 0.618034f);
        const float h2 = frac(h * 7.3f + 0.21f);
        const float x0 = 0.5f + (h - 0.5f) * 0.18f;                      // 밑동 자리
        const float lean = (h2 - 0.5f) * 0.55f;                          // 기울기 (끝에서 가로로 얼마나)
        const float bend = (frac(h * 3.7f) - 0.5f) * 0.25f;              // 휨
        const float len = 0.7f + 0.3f * frac(h * 5.1f);
        const float t = uv.y / len;
        const float xc = x0 + lean * t + bend * t * t;
        const float w = max(hw0 * (0.7f + 0.6f * h2) * pow(saturate(1.0f - t), 0.8f), px * 0.55f);
        const float dx = (uv.x - xc) * rsqrt(1.0f + lean * lean);
        const float dd = abs(dx) - w + max(uv.y - len, 0.0f);   // 끝 너머는 끝까지 거리 (1e9 같은 먼 값은 화면 미분을 망친다)
        if (dd < best)
        {
            best = dd;
            along = saturate(t);
            across = dx / max(w, 1e-4f);
            index = (i + 1.0f) / count;
        }
    }
    const float a = saturate(0.5f - best / clamp(fwidth(best), 1e-4f, 0.05f));
    return float4(0.5f + 0.5f * clamp(across, -1.0f, 1.0f), along, 0.1f + 0.9f * index, a);
}

// 고사리 잎: 가운데 잎줄기 (카드 아래 → 끝) 양쪽에 작은 잎 (gTreeLeafParams.z 쌍) — 아래 1/3 에서 가장 길고 끝으로 짧아진다,
//  작은 잎은 앞으로 60° 비스듬히, 가장자리가 작은 갈래 (깃꼴 겹잎). 반환 across = 작은 잎 가운데에서 (작은 잎맥), along = 잎줄기 위 자리
float4 TreeFernFrond(float2 uv, float seed)
{
    const int pairs = clamp((int)(gTreeLeafParams.z + 0.5f), 4, 24);
    const float widthScale = saturate(gTreeLeafParams.w / 0.3f);
    const float px = max(max(fwidth(uv.x), fwidth(uv.y)), 1e-5f);
    const float x = uv.x - 0.5f;
    const float ax = abs(x);
    const float side = x < 0.0f ? -1.0f : 1.0f;
    const float y0 = 0.06f, spacing = 0.92f / pairs;
    const float2 dir = float2(0.866f, 0.5f);                                  // 바깥 · 앞 (잎줄기에서 60°)
    const float offs = side > 0.0f ? 0.0f : 0.5f;
    const float yb = uv.y - ax * (dir.y / dir.x);                             // 이 점을 지나는 작은 잎이 잎줄기에서 시작하는 높이
    const float i0 = round((yb - y0) / spacing - offs);
    float best = 10.0f, along = 0.0f, across = 0.0f, index = 0.0f;
    [unroll]
    for (int k = -1; k <= 1; ++k)
    {
        const float i = i0 + k;
        const float yi = y0 + (i + offs) * spacing;
        const float tf = saturate(yi);                                         // 잎줄기 위 자리 (0 밑 → 1 끝)
        const float env = pow(saturate(sin(3.14159265f * pow(tf, 0.7f))), 0.8f) * step(0.0f, yi) * step(yi, 0.98f);
        const float len = 0.46f * widthScale * env * (0.9f + 0.2f * frac(sin(i * 12.9898f + seed * 78.233f) * 43758.5453f));
        const float2 pq = float2(ax, uv.y - yi);
        const float s = clamp(dot(pq, dir), 0.0f, len);
        const float2 q = pq - dir * s;
        const float u = s / max(len, 1e-4f);
        const float lobes = 0.4f + 0.6f * pow(abs(cos(u * 3.14159265f * 7.0f)), 0.7f);   // 깊게 갈라진 작은 갈래 (깃꼴 겹잎)
        const float w = max(spacing * 0.48f * pow(saturate(sin(3.14159265f * min(u * 1.15f, 1.0f))), 0.6f) * lobes, px * 0.55f);
        const float dd = len > 0.003f ? length(float2(0.0f, dot(q, float2(-dir.y, dir.x)))) - w + max(dot(pq, dir) - len, 0.0f) : 10.0f;
        if (dd < best)
        {
            best = dd;
            along = tf;
            across = dot(q, float2(-dir.y, dir.x)) / max(w, 1e-4f);
            index = frac(i * 0.137f) * 0.9f + 0.1f;
        }
    }
    // 가운데 잎줄기 (줄기 색 — b = 0)
    const float rachis = max(ax - max(0.012f * (1.0f - uv.y), px * 0.5f), max(-uv.y, uv.y - 0.99f));
    const bool isRachis = rachis < best;
    const float d = min(best, rachis);
    const float a = saturate(0.5f - d / clamp(fwidth(d), 1e-4f, 0.05f));
    return float4(0.5f + 0.5f * clamp(across, -1.0f, 1.0f), along, isRachis ? 0.0f : index, a);
}

// 꽃 (꽃 카드 — TreeIsFlower): 가운데 (꽃술) 둘레로 꽃잎 N 장 (gTreeFlowerColor.a). 꽃잎 폭은 장 수로 (4 장 = 넓게 겹친 양귀비, 20 장 = 가는 데이지),
//  끝이 둥글고 조금 들쭉날쭉. 반환 along = 가운데에서 꽃잎 끝까지 (0.22 아래 = 꽃술 — 32 의 꽃 색), across = 꽃잎 가운데에서, b = 꽃잎 번호
float4 TreeFlowerPetals(float2 uv, float seed)
{
    const float n = clamp(floor(gTreeFlowerColor.a + 0.5f), 3.0f, 40.0f);
    const float2 p = (uv - 0.5f) * 2.0f;                                       // 카드 가운데 = 꽃 가운데, 가장자리 = 1
    const float r = length(p);
    const float th = atan2(p.y, p.x) + frac(seed * 5.7f) * 6.2831853f;
    const float sector = 6.2831853f / n;
    const float k = floor(th / sector + 0.5f);
    const float dth = th - k * sector;
    const float2 lp = float2(cos(dth), sin(dth)) * r;                           // 꽃잎 틀: x = 꽃잎을 따라, y = 가로
    const float hk = frac(sin(k * 12.9898f + seed * 78.233f) * 43758.5453f);
    const float R = 0.92f * (0.9f + 0.1f * hk);
    const float rc = n > 12.0f ? 0.24f : 0.16f;                                 // 꽃술 반지름 (데이지처럼 꽃잎이 많으면 크다)
    const float wMax = min(R * tan(3.14159265f / n) * 1.25f, 0.42f);
    const float u = saturate((lp.x - rc * 0.6f) / max(R - rc * 0.6f, 1e-3f));
    const float notch = 1.0f - 0.12f * pow(abs(sin(lp.y / max(wMax, 1e-3f) * 4.5f)), 4.0f) * smoothstep(0.75f, 1.0f, u);   // 끝 톱니
    const float w = wMax * pow(saturate(sin(3.14159265f * min(u * 0.92f + 0.08f, 1.0f))), 0.55f) * notch;
    const float petal = max(abs(lp.y) - w, max(rc * 0.6f - lp.x, lp.x - R));
    const float center = r - rc;
    const float d = min(petal, center) - 0.35f * max(fwidth(uv.x), fwidth(uv.y)) * 2.0f;
    const float a = saturate(0.5f - d / clamp(fwidth(d), 1e-4f, 0.05f));
    const float along = center < petal ? (r / rc) * 0.2f : 0.22f + 0.78f * u;
    return float4(0.5f + 0.5f * clamp(lp.y / max(w, 1e-3f), -1.0f, 1.0f), along, 0.1f + 0.9f * frac(k / n + 0.5f), a);
}

// 아틀라스와 같은 뜻을 돌려준다: r = 잎맥에서 거리 (±, 0.5 = 가운데), g = 잎 안 위치 (0 꼭지 → 1 끝), b = 잎 번호 (0 = 잎자루), a = 덮임.
//  덮임은 가장자리 거리를 화면 미분으로 한 픽셀 폭만 부드럽게 (알파 컷 0.5 가 가장자리) — 픽셀 셰이더 전용
float4 TreeLeafProcedural(float2 uv, float seed)
{
    const int style = TreeLeafStyle();
    float4 o;
    if (TreeIsFlower(seed))
        o = TreeFlowerPetals(uv, seed);
    else if (style == 8)
        o = TreeGrassBlades(uv, seed);
    else if (style == 9)
        o = TreeFernFrond(uv, seed);
    else if (style == 4)
        o = TreePineNeedles(uv, seed);
    else if (style == 5)
        o = TreeSpruceNeedles(uv, seed);
    else if (style == 3)
        o = TreeMapleLeaf(uv, seed);
    else
    {
        const int shape = (int)(gTreeLeafColor2.a + 0.5f);
        const float x = uv.x - 0.5f;
        const float kPetiole = style == 2 ? 0.14f : (style == 1 ? 0.07f : (style == 6 ? 0.06f : (style == 7 ? 0.08f : 0.1f)));   // 잎자루 (카드 길이 비율): 자작은 길고 너도밤 · 타원 잎은 짧다
        const bool petiole = uv.y < kPetiole;
        const float t = saturate((uv.y - kPetiole) / (1.0f - kPetiole));
        // 반폭: 잎자루는 가는 줄 (밑동이 조금 굵다), 잎몸은 모양 식
        // 땅 식물 (본 없음 — 정사각 카드) 은 잎 폭 = 잎 길이 값 (LeafLength) × 2 배 (만병초 · 비비추 같은 넓은 잎 송이)
        const float widthScale = gTreeSkin.y > 0.5f ? 1.0f : saturate(gTreeLeafParams.w * 2.0f);
        const float hw = petiole ? 0.025f + 0.015f * (kPetiole - uv.y) / kPetiole : TreeProcLeafHalfWidth(t, style, shape, seed, x < 0.0f ? -1.0f : 1.0f) * widthScale;
        // 멀어서 잎이 픽셀 몇 개뿐이면 반 픽셀쯤 두껍게 — 회양목처럼 작은 잎 (2 ~ 3 cm) 이 알파 자르기에서 사라져 덤불이 성겨지지 않게
        const float d = abs(x) - hw - 0.35f * max(fwidth(uv.x), fwidth(uv.y));
        const float a = saturate(0.5f - d / clamp(fwidth(d), 1e-4f, 0.05f));
        o = float4(0.5f + 0.5f * clamp(x / max(hw, 1e-3f), -1.0f, 1.0f), petiole ? 0.0f : t, petiole ? 0.0f : 1.0f, a);
    }
    return o;
}

// 카드 uv(v = 0 이 잔가지 쪽) → 아틀라스 칸 하나. 시드로 네 변형 중 하나 + 좌우 뒤집기
float4 TreeLeafAtlas(float2 uv, float seed)
{
    const float cell = floor(frac(seed) * 4.0f);
    const float2 offset = float2(fmod(cell, 2.0f), floor(cell * 0.5f)) * 0.5f;
    float2 c = float2(uv.x, 1.0f - uv.y);
    if (frac(seed * 7.31f) > 0.5f)
        c.x = 1.0f - c.x;
    return gTreeLeafTex.Sample(samTreeLeaf, offset + (0.004f + saturate(c) * 0.992f) * 0.5f);
}

// 잎 한 칸: 텍스처 없는 종 (Skeletal) 은 식으로, 아니면 구운 아틀라스
float4 TreeLeafSample(float2 uv, float seed)
{
    float4 leaf;
    if (gTreeProc.x > 0.5f)
        leaf = TreeLeafProcedural(uv, seed);
    else
        leaf = TreeLeafAtlas(uv, seed);
    return leaf;
}

// 잎 자르기 (본 패스·그림자·깊이 패스 공용)
void TreeLeafClip(float2 uv, float seed)
{
    clip(TreeLeafSample(uv, seed).a - 0.5f);
}

// ---------------------------------------------------------------- 텍스처 없는 수피 (Skeletal — 오래된 참나무, 사실적)
// 실제 크기 (m) 로 만든 높이: 판 윗면은 평평하고 거칠며 (mm ~ cm 울퉁불퉁 · 비늘 · 구멍), 골은 폭 1 ~ 2 cm · 깊이 2 ~ 3.5 cm 의 가파르고 들쭉날쭉한 벽,
//  마루는 두 단계로 구불거리며 갈라졌다 다시 만나고, 일부 판은 가로로 끊긴다. 노이즈는 가지 둘레의 실제 원통 위 (물체 공간 m) 에서 재므로
//  이음매 · 늘어남이 없다. 반환 높이 · 기울기는 m 단위 → 노멀이 실제 경사 (부풀린 엠보싱이 아니다). 픽셀보다 잔 층은 화면 크기만큼 옅게
float2 TreeHash22(float2 p)
{
    float3 p3 = frac(float3(p.xyx) * float3(0.1031f, 0.1030f, 0.0973f));
    p3 += dot(p3, p3.yzx + 33.33f);
    return frac((p3.xx + p3.yz) * p3.zy);
}

// 둘레로 감기는 노이즈 (예전 호출용): 둘레 위치를 원 위에서
float TreeRingNoise(float u, float along, float featuresAround, float seed)
{
    const float a = u * 6.2831853f;
    const float R = featuresAround * 0.15915494f;
    return TreeValueNoise(float3(cos(a) * R, sin(a) * R, along + seed));
}

// 원통 위 fbm (c = 수피 위 점, m · freq = 1 m 당 주기 · 옥타브 수 · 옥타브마다 화면 크기 감쇠). -0.5 ~ 0.5
float TreeBarkFbm(float3 c, float freq, int octaves, float px, float seed)
{
    float n = 0.0f, amp = 0.5f, norm = 0.0f;
    [loop] for (int k = 0; k < octaves; ++k)
    {
        const float fade = saturate(1.0f / (freq * px * 3.0f) - 0.5f);   // 한 주기가 픽셀 3 개보다 작으면 옅게
        n += amp * fade * (TreeValueNoise(c * freq + seed + k * 17.31f) - 0.5f);
        norm += amp;
        amp *= 0.5f;
        freq *= 2.03f;
    }
    return n / max(norm, 1e-4f);
}

// 늘인 보로노이 (둘레 칸을 감는다): edge = F2 − F1 (칸 단위), id = 가장 가까운 칸 난수
void TreeBarkVoronoi(float2 q, float around, float2 aspect, out float edge, out float id)
{
    const float2 i = floor(q);
    const float2 f = frac(q);
    float d1 = 8.0f, d2 = 8.0f;
    id = 0.0f;
    [unroll] for (int y = -1; y <= 1; ++y)
    {
        [unroll] for (int x = -1; x <= 1; ++x)
        {
            const float2 c = float2((float)x, (float)y);
            float2 cell = i + c;
            cell.x -= around * floor(cell.x / around);
            const float2 h = TreeHash22(cell);
            const float2 r = (c + 0.1f + 0.8f * h - f) * aspect * (0.8f + 0.45f * h.y);
            const float d = dot(r, r);
            if (d < d1)
            {
                d2 = d1;
                d1 = d;
                id = h.x + h.y * 7.13f;
            }
            else if (d < d2)
                d2 = d;
        }
    }
    edge = sqrt(d2) - sqrt(d1);
}

struct TreeBarkProcInfo
{
    float H;          // 높이 (m, 0 = 판 윗면 평균, 음수 = 골)
    float Depth;      // 0 판 위 ~ 1 골 바닥
    float Crack;      // 1 = 판을 가로지르는 금 안
    float Plate;      // 판마다 난수 (0 ~ 1)
    float Speckle;    // 잔 얼룩 (-0.5 ~ 0.5) — 사진 같은 거친 결
    float Weather;    // 0 ~ 1 바래서 회색인 곳
    float Lichen;     // 0 ~ 1 껍질 지의류
    float Mark;       // 0 ~ 1 무늬 색 (BarkAccent) 의 몫 — 자작 껍질눈 · 밑동 검은 골 · 잔가지, 소나무 위쪽 주황 껍질
};

// 수피 꼴 (TreeDesc::ProcBark — gTreeProc.y): 0 참나무, 1 너도밤, 2 자작, 3 단풍, 4 소나무, 5 가문비
int TreeBarkStyle()
{
    return (int)(gTreeProc.y + 0.5f);
}

// 판 · 골 수피의 크기 (물리 단위 m): 칸 폭 (둘레), 세로 칸 (q.y = 길이 / AlongS, 거리에서 세로 AspectY 배 — 칸 높이 ≈ AlongS / AspectY),
//  골 반폭 (HalfW0 + HalfW1 × 칸 난수), 골 깊이, 판을 가로지르는 금의 몫, 판 위 울퉁불퉁 · 일어난 비늘의 높이
struct TreeBarkCells
{
    float CellW, AlongS, AspectY, HalfW0, HalfW1, Depth, CrackRate, Bumps, Flakes, Jitter;   // Jitter = 판마다 높이 어긋남 (m — 겹친 비늘 · 두꺼운 판)
};

TreeBarkCells TreeBarkCellsOf(int style)
{
    TreeBarkCells k;
    // 참나무: 칸 ~6.5 cm · 세로 ~0.5 m 에 걸쳐 갈라졌다 만나는 마루, 골 반폭 0.7 ~ 1.4 cm · 깊이 2.5 cm, 판의 30 % 에 금
    k.CellW = 0.065f; k.AlongS = 0.15f; k.AspectY = 0.3f; k.HalfW0 = 0.007f; k.HalfW1 = 0.007f; k.Depth = 0.025f; k.CrackRate = 0.3f; k.Bumps = 0.007f; k.Flakes = 0.0025f; k.Jitter = 0.0f;
    if (style == 3)
    {
        // 단풍: 잘게 얽힌 얕은 골 (칸 3.2 cm, 세로로 길게 — 마루가 그물처럼 갈라졌다 만난다), 금 드묾
        k.CellW = 0.032f; k.AlongS = 0.22f; k.AspectY = 0.25f; k.HalfW0 = 0.004f; k.HalfW1 = 0.003f; k.Depth = 0.012f; k.CrackRate = 0.12f; k.Bumps = 0.003f; k.Flakes = 0.0012f; k.Jitter = 0.0f;
    }
    else if (style == 4)
    {
        // 소나무 (아래 줄기): 두꺼운 판 (폭 10 cm · 높이 20 cm), 판 사이 골이 넓고 깊다, 판이 자주 가로로 끊긴다
        k.CellW = 0.10f; k.AlongS = 0.12f; k.AspectY = 0.6f; k.HalfW0 = 0.010f; k.HalfW1 = 0.008f; k.Depth = 0.028f; k.CrackRate = 0.5f; k.Bumps = 0.008f; k.Flakes = 0.004f; k.Jitter = 0.004f;
    }
    else if (style == 5)
    {
        // 가문비: 얇고 둥근 비늘 (3 ~ 5 cm) 이 겹쳐 — 골은 가늘고 얕게, 비늘마다 높이 · 색이 달라 조각조각 일어나 보인다 (골만 그으면 도마뱀 무늬)
        k.CellW = 0.035f; k.AlongS = 0.04f; k.AspectY = 0.75f; k.HalfW0 = 0.0018f; k.HalfW1 = 0.0012f; k.Depth = 0.004f; k.CrackRate = 0.0f; k.Bumps = 0.002f; k.Flakes = 0.004f; k.Jitter = 0.003f;
    }
    else if (style == 2)
    {
        // 자작 밑동: 검게 갈라진 골 (5 cm 칸)
        k.CellW = 0.05f; k.AlongS = 0.1f; k.AspectY = 0.35f; k.HalfW0 = 0.006f; k.HalfW1 = 0.006f; k.Depth = 0.02f; k.CrackRate = 0.25f; k.Bumps = 0.004f; k.Flakes = 0.0015f; k.Jitter = 0.0f;
    }
    return k;
}

// 판 · 골: 두 단계로 구불거리는 늘인 보로노이 사이 골 + 판을 가로지르는 금 + 판 윗면 울퉁불퉁. 반환 = 높이 (m), info 의 Depth · Crack · Plate
float TreeBarkPlates(float2 uv, float3 c, float circ, float px, float depthScale, TreeBarkCells k, inout TreeBarkProcInfo o)
{
    const float D = k.Depth * depthScale;
    const float around = max(3.0f, round(circ / k.CellW));
    const float cellW = circ / around;
    const float2 warp1 = float2(TreeBarkFbm(c, 4.0f, 2, px, 1.3f), TreeBarkFbm(c, 3.0f, 2, px, 7.9f));
    const float2 warp2 = float2(TreeBarkFbm(c, 14.0f, 2, px, 3.7f), TreeBarkFbm(c, 11.0f, 2, px, 5.1f));
    const float2 q = float2(uv.x * around, uv.y / k.AlongS) + warp1 * float2(1.2f, 1.0f) + warp2 * float2(0.35f, 0.3f);
    float edge, id;
    TreeBarkVoronoi(q, around, float2(1.0f, k.AspectY), edge, id);
    o.Plate = frac(id * 0.6180339f);
    // 골까지 거리 (m) — 벽을 들쭉날쭉하게 (잔 노이즈로 흔든다)
    const float ragged = TreeBarkFbm(c, 90.0f, 2, px, 4.2f) * 0.003f * (k.HalfW0 / 0.007f);
    const float dist = edge * cellW * 0.5f + ragged;
    const float halfW = k.HalfW0 + k.HalfW1 * frac(id * 3.17f);
    const float groove = 1.0f - smoothstep(0.0f, halfW, dist);          // 1 = 골 가운데
    o.Depth = pow(saturate(groove), 0.75f);                             // 가파른 벽, 좁은 바닥
    float h = -D * o.Depth * (0.75f + 0.5f * frac(id * 9.7f));

    // 판을 가로지르는 금 (판마다 다른 높이 · 기울기, 물결)
    const float row = uv.y / (0.08f + 0.07f * frac(id * 7.31f)) + uv.x * around * (frac(id * 5.17f) - 0.5f) * 0.4f + frac(id * 3.71f)
        + TreeBarkFbm(c, 25.0f, 2, px, 6.6f) * 1.2f;
    const float crackW = 0.08f + 0.06f * frac(id * 13.1f);
    const float toCrack = 1.0f - abs(frac(row) - 0.5f) * 2.0f;          // 0 = 금 가운데 (정수 줄)
    o.Crack = (1.0f - smoothstep(0.0f, crackW, toCrack)) * step(1.0f - k.CrackRate, frac(id * 11.3f + floor(row + 0.5f) * 0.37f)) * (1.0f - o.Depth);
    h -= D * 0.6f * o.Crack;

    // 판 윗면: 울퉁불퉁 + 잘게 일어난 비늘 · 구멍
    const float bumps = TreeBarkFbm(c, 45.0f, 4, px, 2.1f);
    h += (1.0f - o.Depth) * bumps * k.Bumps;
    const float flakes = TreeBarkFbm(c * float3(1.0f, 0.35f, 1.0f), 260.0f, 2, px, 8.8f);
    h += (1.0f - o.Depth) * max(flakes, 0.0f) * k.Flakes;
    h += (1.0f - o.Depth) * (frac(id * 5.37f) - 0.5f) * k.Jitter;

    // 골 무늬가 픽셀 4 개보다 작으면 (멀리) 평균으로 — 반짝임 · 무아레 없이
    const float macro = saturate(cellW / (px * 4.0f) - 0.5f);
    h = lerp(-D * 0.25f, h, macro);
    o.Depth = lerp(0.25f, o.Depth, macro);
    o.Crack *= macro;
    return h;
}

// uv = (둘레 0 ~ 1, 가지 길이 m — 줄기는 땅에서 높이), r0 = 가지 반지름 (m), px = 픽셀 하나 (m), depthScale = 골 깊이 배율 (RidgeDepth).
//  full = false: 높이만 (경사를 잴 옆 점 — 색 층 (바램 · 지의류) 은 계산하지 않는다). 수피 꼴은 gTreeProc.y
TreeBarkProcInfo TreeProcBark(float2 uv, float r0, float px, float depthScale, bool full)
{
    TreeBarkProcInfo o;
    o.H = 0.0f; o.Depth = 0.0f; o.Crack = 0.0f; o.Plate = 0.5f; o.Weather = 0.0f; o.Lichen = 0.0f; o.Mark = 0.0f;
    const int style = TreeBarkStyle();
    const float circ = 6.2831853f * r0;
    const float a = uv.x * 6.2831853f;
    const float3 c = float3(cos(a) * r0, uv.y, sin(a) * r0);          // 수피 위 점 (가지 축 기준, m)
    const float plateAmount = smoothstep(0.025f, 0.1f, r0);            // 가는 가지는 판 없이 매끈
    o.Speckle = TreeBarkFbm(c, 600.0f, 2, px, 12.5f);
    const float bumps = TreeBarkFbm(c, 45.0f, 4, px, 2.1f);
    float h;
    float lichenFrom = 0.17f;                                          // 지의류 문턱 (낮을수록 넓게)
    if (style == 1)
    {
        // 너도밤: 매끈한 회색 껍질 — 넓게 일렁이는 면 + 희미한 가로 주름 (가지 목 · 마디 아래), 지의류 · 얼룩이 넓다
        const float wav = TreeBarkFbm(c, 6.0f, 3, px, 3.3f);
        const float ring = pow(saturate(1.0f - abs(frac(uv.y / 0.35f + TreeBarkFbm(c, 3.0f, 2, px, 9.1f) * 2.0f) - 0.5f) * 10.0f), 2.0f);
        h = wav * 0.0015f + ring * 0.0006f + o.Speckle * 0.0002f;
        o.Plate = saturate(0.5f + wav * 1.5f);
        lichenFrom = 0.12f;
    }
    else if (style == 2)
    {
        // 자작: 흰 종이 껍질 — 아주 매끈, 가로 껍질눈 (어두운 줄 1 ~ 4 cm × 2 ~ 4 mm, 칸의 70 %). 둘레 칸 수는 정수 (이음매 없음)
        const float aroundL = max(3.0f, round(circ / 0.04f));
        const float2 g = float2(uv.x * aroundL, uv.y / 0.022f);
        float2 gi = floor(g);
        const float2 gf = frac(g) - 0.5f;
        gi.x -= aroundL * floor(gi.x / aroundL);
        const float2 hh = TreeHash22(gi + 17.0f);
        const float2 off = (hh - 0.5f) * float2(0.3f, 0.25f);
        const float2 size = float2(0.2f + 0.45f * hh.x, 0.08f + 0.1f * hh.y);
        const float dash = (1.0f - smoothstep(0.7f, 1.0f, length((gf - off) / size))) * step(0.3f, frac(hh.x * 7.7f + hh.y));
        // 껍질눈이 픽셀보다 작으면 (멀리) 옅게
        const float fineFade = saturate(0.04f * min(size.x, 1.0f) / (px * 2.0f) - 0.5f);
        o.Mark = dash * (0.65f + 0.35f * hh.y) * fineFade;
        h = -dash * fineFade * 0.0005f + o.Speckle * 0.0002f + bumps * 0.0004f;
        o.Plate = hh.y;
        // 밑동: 검게 갈라진 골 (줄기, 2 m 아래로 갈수록 깊고 넓게)
        const float baseAmt = smoothstep(2.2f, 0.3f, uv.y) * smoothstep(0.08f, 0.14f, r0);
        if (baseAmt > 0.01f)
        {
            TreeBarkProcInfo b = o;
            const float hp = TreeBarkPlates(uv, c, circ, px, depthScale * baseAmt, TreeBarkCellsOf(2), b);
            h = lerp(h, hp, saturate(baseAmt * 1.5f));
            o.Depth = b.Depth * baseAmt;
            o.Crack = b.Crack * baseAmt;
            o.Mark = max(o.Mark, baseAmt * (0.55f + 0.45f * b.Depth));
        }
        // 잔가지: 어두운 적갈색 (희지 않다)
        o.Mark = max(o.Mark, 1.0f - smoothstep(0.008f, 0.02f, r0));
    }
    else
    {
        // 판 · 골 (참나무 · 단풍 · 소나무 · 가문비)
        h = TreeBarkPlates(uv, c, circ, px, depthScale, TreeBarkCellsOf(style), o);
        h += o.Speckle * 0.0006f;
        if (style == 4)
        {
            // 소나무 위쪽 줄기 · 가지: 얇게 벗겨지는 주황 껍질 — 골이 얕고 조각이 잘다 (아래는 회갈색 두꺼운 판)
            //  (잔가지 — 반지름 2 ~ 5 cm 아래 — 는 회갈색)
            const float upper = r0 < 0.12f ? smoothstep(0.02f, 0.05f, r0) : smoothstep(gTreeProc.w - 1.5f, gTreeProc.w + 1.5f, uv.y);
            h *= lerp(1.0f, 0.25f, upper);
            o.Depth *= lerp(1.0f, 0.4f, upper);
            o.Mark = upper * (0.7f + 0.3f * o.Plate);
        }
        // 가는 가지: 판 · 골 없이 매끈한 결과 잔 얼룩만
        h = lerp(bumps * 0.002f + o.Speckle * 0.0004f, h, plateAmount);
        o.Depth *= plateAmount;
        o.Crack *= plateAmount;
    }

    // 바램 (넓은 회색 얼룩) · 껍질 지의류 (2 ~ 4 cm 점, 가장자리가 거칠다) — 색에만
    if (full)
    {
        o.Weather = smoothstep(-0.1f, 0.25f, TreeBarkFbm(c, 2.5f, 3, px, 21.0f));
        o.Lichen = smoothstep(lichenFrom, lichenFrom + 0.07f, TreeBarkFbm(c, 22.0f, 3, px, 31.0f) + o.Speckle * 0.3f) * (1.0f - o.Depth);   // 판 위 일부만
        o.Lichen *= style == 1 || style == 2 ? 1.0f : plateAmount;
    }
    o.H = h;
    return o;
}

// 예전 이름 (참나무 차세대 1 단계) — 수피 꼴을 gTreeProc.y 로 고르는 TreeProcBark 와 같다
TreeBarkProcInfo TreeOakBark(float2 uv, float r0, float px, float depthScale, bool full)
{
    return TreeProcBark(uv, r0, px, depthScale, full);
}

// 반환: xy = 경사 (m/m — 둘레 · 가지 방향), z = 높이 (m). info = 색에 쓰는 층 값
float3 TreeBarkProcedural(float2 uv, float r0, out TreeBarkProcInfo info)
{
    const float circ = 6.2831853f * r0;
    const float px = max(max(fwidth(uv.y), fwidth(uv.x) * circ), 1e-5f);   // 픽셀 하나 (m)
    const float depthScale = gTreeBarkParams.x / 0.04f;                     // RidgeDepth
    info = TreeProcBark(uv, r0, px, depthScale, true);
    const float e = clamp(px, 0.0008f, 0.006f);                            // 경사를 잴 간격 ≈ 픽셀
    const float hu = TreeProcBark(uv + float2(e / circ, 0.0f), r0, px, depthScale, false).H;
    const float hv = TreeProcBark(uv + float2(0.0f, e), r0, px, depthScale, false).H;
    // 경사는 2.2 (66°) 까지 — 골 벽이 거의 눕은 법선이 되면 하늘빛에 하얗게 뜬다 (노멀 맵이 흔히 자르는 만큼)
    float2 g = float2(hu - info.H, hv - info.H) / e;
    g *= min(1.0f, 2.2f / max(length(g), 1e-5f));
    return float3(g, info.H);
}

// 수피: uv = (둘레 0~1, 길이 m), r0 = 가지 밑동 반지름. 둘레에 타일을 정수 번 두르고 세로로 늘인다
//  반환: xy = 기울기 (1 m 당, 둘레 / 가지 방향), z = 높이
float3 TreeBarkTile(float2 uv, float r0)
{
    const float freq = gTreeBarkParams.y;
    const float circumference = 6.2831853f * r0;
    const float tiles = max(1.0f, round(circumference * freq / kTreeBarkCells));
    const float alongScale = freq * 0.16f;   // 세로 칸 = 가로 칸의 약 6 배 길이
    const float4 t = gTreeBarkTex.Sample(samTreeBark, float2(uv.x * tiles, uv.y * alongScale / kTreeBarkCells));
    const float2 g = (t.rg - 0.5f) * 16.0f;  // 칸 당 높이 변화
    return float3(g.x * (kTreeBarkCells * tiles / circumference), g.y * alongScale, t.b);
}

// 텍스처 없는 종 (Skeletal) 은 수피 꼴 식 (TreeProcBark), 아니면 구운 균열 타일
float3 TreeBarkSample(float2 uv, float r0)
{
    float3 bark;
    if (gTreeProc.x > 0.5f)
    {
        TreeBarkProcInfo info;
        bark = TreeBarkProcedural(uv, r0, info);
    }
    else
        bark = TreeBarkTile(uv, r0);
    return bark;
}

// ---------------------------------------------------------------- 수피 테셀레이션 (Skeletal — 가까운 줄기 · 굵은 가지를 실제로 파낸다)
// 조절점 = 본 · 바람이 적용된 월드 자리 (정점 셰이더), 나눔 = 60. Tessellation.fx 의 TessFactors (카메라 거리 · 화면 밖 패치 버리기 —
//  본 패스와 깊이 프리패스가 같은 값), 변위 = TreeProcBark 의 높이 (m) 를 법선 쪽으로 (골은 안으로, 판 위의 울퉁불퉁은 밖으로).
//  가는 가지 (판이 없는 반지름 2.5 cm 아래) 는 나눔 1. 그 패스의 LOD 가 아닌 인스턴스는 나눔 0 (그리지 않는다).
//  자리 계산은 precise (깊이 프리패스와 EQUAL) — 픽셀 크기는 fwidth 대신 거리 × 픽셀 각 (두 패스가 같은 값)
#ifdef NOVA_TESSELLATION_FX
static const float kTreeTessPixelAngle = 0.0011f;   // 픽셀 하나의 각 (라디안 — 1080p · 세로 시야 60° 쯤): 잔결을 옅게 하는 기준

struct TreeTessCP
{
    float3 PosW : POSITION0;
    float3 PosL : POSITION1;
    float3 NormalW : NORMAL;
    float3 AxisW : TANGENT;
    float2 UV : TEXCOORD0;
    float AO : TEXCOORD1;
    float Seed : TEXCOORD2;
    float3 AxisL : TEXCOORD3;
    float BranchRadius : TEXCOORD4;
    float Tint : TEXCOORD5;
    float2 Fade : TEXCOORD6;
    float Visible : TEXCOORD7;
    float2 Crown : TEXCOORD8;   // 수관 빛 부피 (해 쪽 투과, 하늘 보임) — 본 패스만 (깊이 프리패스는 1)
};

TreeTessCP TreeTessVS(TreeVertexIn vin, TreeInstanceIn inst)
{
    TreeTessCP o;
    float3 normalW, axisW;
    precise float3 posW = TreeWorldPosAxis(vin, inst, normalW, axisW);
    o.PosW = posW;
    o.PosL = vin.PosL;
    o.NormalW = normalW;
    o.AxisW = axisW;
    o.UV = vin.UV;
    o.AO = vin.Axis.w;
    o.Seed = vin.Phase.z;
    o.AxisL = vin.Axis.xyz;
    o.BranchRadius = vin.Phase.w;
    o.Tint = inst.Extra.x;
    float2 fade;
    o.Visible = TreeLodSelect(inst, fade) ? 1.0f : 0.0f;
#ifdef NOVA_TREE_LIT
    o.Crown = TreeCrownLightInstance(vin.PosL, vin.NormalL, inst.World);
#else
    o.Crown = float2(1.0f, 1.0f);
#endif
    o.Fade = fade;
    return o;
}

TessPatch TreeTessPatchHS(InputPatch<TreeTessCP, 3> p)
{
    TessPatch t;
    if (p[0].Visible < 0.5f)
    {
        t.Edge[0] = t.Edge[1] = t.Edge[2] = 0.0f;
        t.Inside = 0.0f;
    }
    else if (p[0].BranchRadius < 0.025f)
    {
        t.Edge[0] = t.Edge[1] = t.Edge[2] = 1.0f;
        t.Inside = 1.0f;
    }
    else
        t = TessFactors(p[0].PosW, p[1].PosW, p[2].PosW);
    return t;
}

[domain("tri")]
[partitioning("fractional_odd")]
[outputtopology("triangle_cw")]
[outputcontrolpoints(3)]
[patchconstantfunc("TreeTessPatchHS")]
[maxtessfactor(64.0f)]
TreeTessCP TreeTessHS(InputPatch<TreeTessCP, 3> p, uint i : SV_OutputControlPointID)
{
    return p[i];
}

// 영역 점 (무게 중심 w) 의 변위된 점 — 본 패스 (32) · 깊이 프리패스 (28) 의 Domain 이 같은 식
TreeTessCP TreeTessEvaluate(const OutputPatch<TreeTessCP, 3> tri, float3 w)
{
    TreeTessCP o = tri[0];
    precise const float3 p = tri[0].PosW * w.x + tri[1].PosW * w.y + tri[2].PosW * w.z;
    precise const float3 nRaw = tri[0].NormalW * w.x + tri[1].NormalW * w.y + tri[2].NormalW * w.z;
    precise const float3 n = nRaw * rsqrt(max(TESS_DOT3(nRaw, nRaw), 1e-12f));
    precise const float2 uv = tri[0].UV * w.x + tri[1].UV * w.y + tri[2].UV * w.z;
    precise const float3 toEye = p - gTessEye.xyz;
    precise const float dist = sqrt(TESS_DOT3(toEye, toEye));
    precise const float px = max(dist * kTreeTessPixelAngle, 1e-4f);
    precise const float h = TreeProcBark(uv, max(tri[0].BranchRadius, 0.005f), px, gTreeBarkParams.x / 0.04f, false).H;
    precise const float3 displaced = p + n * h;
    o.PosW = displaced;
    o.NormalW = n;
    o.UV = uv;
    o.PosL = tri[0].PosL * w.x + tri[1].PosL * w.y + tri[2].PosL * w.z;
    o.AxisW = tri[0].AxisW * w.x + tri[1].AxisW * w.y + tri[2].AxisW * w.z;
    o.AxisL = tri[0].AxisL * w.x + tri[1].AxisL * w.y + tri[2].AxisL * w.z;
    o.AO = tri[0].AO * w.x + tri[1].AO * w.y + tri[2].AO * w.z;
    o.Crown = tri[0].Crown * w.x + tri[1].Crown * w.y + tri[2].Crown * w.z;
    return o;
}
#endif
