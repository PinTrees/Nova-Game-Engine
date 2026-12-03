//=============================================================================
// 28. Ssao.fx — 화면 공간 앰비언트 오클루전 (Volume 의 Screen Space Ambient Occlusion)
//  1) Ssao     : AO (계산 크기 = 반 또는 전체 해상도) — GTAO (Ground Truth AO, Jimenez 2016 · Unreal 의 GTAO · HDRP 의 Ambient Occlusion):
//                화면 방향 슬라이스마다 양쪽 호라이즌 (깊이가 막는 가장 높은 각) 을 찾아 코사인 가중으로 보이는 몫을 적분
//  2) Temporal : 지난 프레임 결과를 이번 자리로 되돌려 섞는다 (깊이가 맞을 때만, 이웃 범위로 자름) — 표본이 프레임마다 돈다
//  3) (28. SsaoBlur) 가장자리를 지키는 흐림
//  4) Upsample : 전체 해상도로 — 깊이 · 노멀이 비슷한 AO 텍셀만 섞는다 (윤곽 후광 없음)
//  노멀 · 깊이 (28. SsaoNormalDepth: xyz 뷰 노멀, w 뷰 깊이) 는 늘 점으로 읽는다 — 선형으로 읽으면 윤곽을 사이에 둔
//  깊이 · 노멀이 섞여 엉뚱한 위치가 되고, 그 자리가 가려진 것처럼 얇은 선이 남았다
//=============================================================================
cbuffer cbPerFrame
{
    float4x4 gViewToTexSpace;      // Proj × 텍스처 (NDC → [0,1])
    float4 gOffsetVectors[14];
    float4 gFrustumCorners[4];     // 화면 구석의 뷰 방향 (z = 1)

    // 뷰 공간 (m)
    float gOcclusionRadius = 0.5f;
    float gOcclusionFadeStart = 0.2f;
    float gOcclusionFadeEnd = 2.0f;
    float gSurfaceEpsilon = 0.05f;
    float4 gSsaoParams = float4(1.0f, 100.0f, 0.0f, 0.0f);   // x 세기 (보이는 몫의 2.2 × x 제곱), y Falloff Distance (m — 끝 20 % 에서 사라진다), zw 무작위 무늬 이동 (프레임마다)
    float4 gAoSize = float4(1.0f, 1.0f, 1.0f, 1.0f);          // xy 계산 크기 (텍셀), z 전체 해상도 픽셀 / 계산 텍셀 (1 · 2)
    // GTAO: x 깊이 1 m 에서 1 m 가 전체 해상도 몇 픽셀 (½ 높이 × 투영 _22), y · z 거리 감쇠 (가림 = saturate(거리 × y + z) — 반지름의 61.5 % 에서 0 까지),
    //  w 잡음 프레임 (시간 누적이면 0 ~ 63, 아니면 0)
    float4 gGtao = float4(500.0f, -3.25f, 2.6f, 0.0f);

    // Temporal
    float4x4 gCurViewToPrevClip;   // 이번 뷰 공간 → 지난 프레임 클립 (그 프레임의 지터 투영)
    float4 gTemporal = float4(0.9f, 0.0f, 0.0f, 0.0f);       // x 히스토리 비중, y 히스토리 있음 (0 · 1)
    float4 gMotionInfo = float4(0.0f, 0.0f, 0.0f, 0.0f);     // x 1 = 모션 벡터 있음, yz = 이번 − 지난 프레임 지터 (uv)
};

Texture2D gNormalDepthMap;
Texture2D gRandomVecMap;
Texture2D gAoRaw;          // Temporal: 이번 AO / Upsample: 흐린 AO (계산 크기)
Texture2D gAoHistory;      // Temporal: 지난 결과 (r = AO, g = 뷰 깊이)
Texture2D gMotionVectors;  // Temporal: 모션 벡터 (63. MotionVectors — 지터 뺀 uv 의 이번 − 지난, 전체 해상도)

SamplerState samNormalDepth
{
    Filter = MIN_MAG_MIP_POINT;
    // 화면 밖 = 아주 먼 깊이 (가리지 않는다)
    AddressU = BORDER;
    AddressV = BORDER;
    BorderColor = float4(0.0f, 0.0f, 0.0f, 1e5f);
};

SamplerState samRandomVec
{
    Filter = MIN_MAG_MIP_POINT;   // 텍셀마다 다른 방향 (선형이면 이웃과 섞여 짧아진다)
    AddressU = WRAP;
    AddressV = WRAP;
};

SamplerState samPointClamp
{
    Filter = MIN_MAG_MIP_POINT;
    AddressU = CLAMP;
    AddressV = CLAMP;
};

struct VertexIn
{
    float3 PosL : POSITION;
    float3 ToFarPlaneIndex : NORMAL;
    float2 Tex : TEXCOORD;
};

struct VertexOut
{
    float4 PosH : SV_POSITION;
    float3 ToFarPlane : TEXCOORD0;
    float2 Tex : TEXCOORD1;
};

VertexOut VS(VertexIn vin)
{
    VertexOut vout;
    vout.PosH = float4(vin.PosL, 1.0f);   // 이미 NDC
    vout.ToFarPlane = gFrustumCorners[vin.ToFarPlaneIndex.x].xyz;   // 구석 번호는 노멀 x 에
    vout.Tex = vin.Tex;
    return vout;
}

// 계산 텍셀이 대표하는 전체 해상도 픽셀 (반 해상도 = 2 x 2 의 왼쪽 위)
float4 NormalDepthAt(int2 aoPixel)
{
    return gNormalDepthMap.Load(int3(aoPixel * (int)gAoSize.z, 0));
}

// 그 대표 픽셀 가운데의 뷰 방향 (z = 1) — 깊이를 읽은 픽셀과 같은 자리에서 위치를 되짚는다
//  (텍셀 가운데에서 보간한 방향을 쓰면 반 해상도에서 반 픽셀 어긋나, 비스듬한 먼 바닥이 옅게 스스로 가려졌다)
float3 ViewDirAt(int2 aoPixel)
{
    uint w, h;
    gNormalDepthMap.GetDimensions(w, h);
    float2 uv = (float2(aoPixel * (int)gAoSize.z) + 0.5f) / float2(w, h);
    // 구석: 0 왼쪽 아래 · 1 왼쪽 위 · 2 오른쪽 위 (uv 는 위가 0)
    return float3(lerp(gFrustumCorners[1].x, gFrustumCorners[2].x, uv.x), lerp(gFrustumCorners[1].y, gFrustumCorners[0].y, uv.y), 1.0f);
}

// 전체 해상도 픽셀의 뷰 위치 (그 픽셀 가운데의 방향 × 깊이 — 깊이를 읽은 자리와 방향이 같은 픽셀). 화면 밖 = 아주 멀리 (가리지 않는다)
float3 ViewPosAtFull(int2 px, int2 size)
{
    float z = 1e5f;
    if (all(px >= 0) && all(px < size))
        z = gNormalDepthMap.Load(int3(px, 0)).w;
    float2 uv = (float2(px) + 0.5f) / float2(size);
    return z * float3(lerp(gFrustumCorners[1].x, gFrustumCorners[2].x, uv.x), lerp(gFrustumCorners[1].y, gFrustumCorners[0].y, uv.y), 1.0f);
}

static const float kGtaoPi = 3.14159265f;

// Interleaved Gradient Noise (Jimenez 2014) — 0 ~ 1
float GtaoNoise(float2 p)
{
    return frac(52.9829189f * frac(dot(p, float2(0.06711056f, 0.00583715f))));
}
static const float kGtaoHalfPi = 1.57079633f;

// GTAO — 슬라이스 gSlices 개 × 쪽마다 걸음 gSteps 개 (Volume 의 Samples: Low 1 × 3 · Medium 2 × 3 · High 3 × 4).
//  슬라이스 = 시선 V 와 화면 방향 ω 가 이루는 평면. 그 평면에 노멀을 내린 각 n 둘레로, 양쪽 호라이즌 각 h0 · h1 사이의 코사인 가중 적분
//  (Jimenez 2016 의 식). 슬라이스 하나의 값은 면이 시선에 비스듬할수록 크게 흔들린다 (75° 면: 0.26 ~ 1.52, 평균 1) — 가리지 않았을 때의
//  값 (cos n + n sin n) 으로 나눈 비 (Σ 보임 / Σ 열림) 로 모은다: 평평한 면은 슬라이스 각과 상관없이 정확히 1 (예전처럼 0 ~ 1 로 자르면
//  1 넘는 슬라이스만 잘려 평평한 바닥 · 비스듬한 면이 옅게 가려졌다). 표본은 반지름 (m) 의 화면 크기 안에서 가까운 쪽에 몰리고 (s²), 거리 감쇠로 반지름 밖 물체는 가리지 않는다
//  (앞에 떠 있는 물체의 윤곽에 후광이 생기지 않게). 슬라이스 각 · 걸음 위치는 픽셀마다 무작위, 시간 누적이면 프레임마다 옮긴다
float4 PS(VertexOut pin, uniform int gSlices, uniform int gSteps) : SV_Target
{
    int2 pix = int2(pin.PosH.xy);
    float4 normalDepth = NormalDepthAt(pix);
    float pz = normalDepth.w;
    if (pz > 1e4f)
        return 1.0f;   // 하늘 · 빈 곳
    float3 N = normalize(normalDepth.xyz + float3(0.0f, 0.0f, -1e-5f));
    float3 p = pz * ViewDirAt(pix);
    float3 V = normalize(-p);
    // 깊이 · 노멀 맵은 RGBA16F — 반정밀 깊이의 계단이 평평한 면을 스스로 가리지 않게 중심을 노멀 쪽으로 (깊이의 0.1 %)
    p += N * (pz * 0.001f + 0.0005f);

    uint fw, fh;
    gNormalDepthMap.GetDimensions(fw, fh);
    const int2 size = int2(fw, fh);
    const float2 center = float2(pix * (int)gAoSize.z) + 0.5f;   // 대표 픽셀 가운데 (전체 해상도 픽셀)
    const float radiusPx = gGtao.x * gOcclusionRadius / pz;       // 반지름의 화면 크기 (전체 해상도 픽셀)
    if (radiusPx < 1.0f)
        return 1.0f;   // 픽셀보다 작다 (아주 멀리)
    const float minS = 1.3f / radiusPx;                           // 첫 표본은 이웃 픽셀부터 (자기 자신을 읽지 않게)

    // 픽셀마다 슬라이스 각 · 걸음 위치: Interleaved Gradient Noise — 이웃 텍셀끼리 고르게 흩어져 (흰 잡음보다) 가장자리를 지키는 흐림이
    //  좁은 면 (비스듬한 옆면 · 윤곽) 에서도 잘 평균한다. 시간 누적이면 프레임마다 옮긴다 (IGN 의 프레임 이동 5.588238)
    const float2 np = pin.PosH.xy + 5.588238f * gGtao.w;
    const float2 noise = float2(GtaoNoise(np), GtaoNoise(np.yx + float2(17.0f, 31.0f)));

    float visibility = 0.0f, openSum = 0.0f;
    [unroll]
    for (int slice = 0; slice < gSlices; ++slice)
    {
        const float phi = (slice + noise.x) * (kGtaoPi / gSlices);
        const float cosPhi = cos(phi), sinPhi = sin(phi);
        const float2 omega = float2(cosPhi, -sinPhi) * radiusPx;   // 화면 (아래가 +y)
        const float3 dirVec = float3(cosPhi, sinPhi, 0.0f);         // 뷰 (위가 +y)
        const float3 orthoDir = dirVec - dot(dirVec, V) * V;
        const float3 axis = normalize(cross(orthoDir, V) + float3(1e-6f, 0.0f, 0.0f));
        const float3 projN = N - axis * dot(N, axis);
        const float projLen = length(projN);
        const float signN = dot(orthoDir, projN) >= 0.0f ? 1.0f : -1.0f;
        const float cosN = saturate(dot(projN, V) / max(projLen, 1e-5f));
        const float n = signN * acos(cosN);
        // 호라이즌의 바닥 (면 자체) — 표본이 멀어 감쇠되면 이쪽으로
        const float lowCos0 = cos(n + kGtaoHalfPi);
        const float lowCos1 = cos(n - kGtaoHalfPi);
        float horizonCos0 = lowCos0, horizonCos1 = lowCos1;
        [unroll]
        for (int st = 0; st < gSteps; ++st)
        {
            float t = (st + noise.y) / gSteps;
            t = t * t + minS;   // 가까운 쪽에 몰림
            const float2 off = omega * t;
            const float3 d0 = ViewPosAtFull(int2(floor(center + off)), size) - p;
            const float3 d1 = ViewPosAtFull(int2(floor(center - off)), size) - p;
            const float l0 = length(d0), l1 = length(d1);
            const float c0 = lerp(lowCos0, dot(d0, V) / max(l0, 1e-5f), saturate(l0 * gGtao.y + gGtao.z));
            const float c1 = lerp(lowCos1, dot(d1, V) / max(l1, 1e-5f), saturate(l1 * gGtao.y + gGtao.z));
            horizonCos0 = max(horizonCos0, c0);
            horizonCos1 = max(horizonCos1, c1);
        }
        // 호라이즌 각 (−ω 쪽 h0, +ω 쪽 h1), 노멀 반구 안으로
        float h0 = -acos(clamp(horizonCos1, -1.0f, 1.0f));
        float h1 = acos(clamp(horizonCos0, -1.0f, 1.0f));
        h0 = n + clamp(h0 - n, -kGtaoHalfPi, kGtaoHalfPi);
        h1 = n + clamp(h1 - n, -kGtaoHalfPi, kGtaoHalfPi);
        const float sinN = sin(n);
        const float arc0 = (cosN + 2.0f * h0 * sinN - cos(2.0f * h0 - n)) * 0.25f;
        const float arc1 = (cosN + 2.0f * h1 * sinN - cos(2.0f * h1 - n)) * 0.25f;
        visibility += projLen * (arc0 + arc1);
        openSum += projLen * (cosN + n * sinN);   // 가리지 않았을 때 (호라이즌 = 면, h = n ± π/2)
    }
    visibility = saturate(visibility / max(openSum, 1e-4f));
    // 반지름이 몇 픽셀밖에 안 되면 (멀리) 옅게 — 반짝임 없이
    visibility = lerp(1.0f, visibility, saturate((radiusPx - 1.0f) * 0.5f));

    // 세기: 보이는 몫의 (2.2 × Intensity) 제곱 — Intensity 1 = Unreal 의 AO Power 2 · XeGTAO 의 Final Value Power 2.2 (물리값보다 접촉이 짙다),
    //  0 = 없음. 카메라에서 Falloff Distance 끝 20 % 에서 사라진다
    const float ao = pow(max(visibility, 1e-4f), 2.2f * gSsaoParams.x);
    const float fade = saturate((gSsaoParams.y - pz) / max(gSsaoParams.y * 0.2f, 1e-3f));
    return lerp(1.0f, ao, fade);
}

// 시간 누적: r = 섞인 AO, g = 이 텍셀의 뷰 깊이 (다음 프레임의 같은 면 판정)
float4 PS_Temporal(VertexOut pin) : SV_Target
{
    int2 pix = int2(pin.PosH.xy);
    float pz = NormalDepthAt(pix).w;
    float raw = gAoRaw.Load(int3(pix, 0)).r;
    if (pz > 1e4f)
        return float4(1.0f, pz, 0.0f, 0.0f);

    // 이웃 3 x 3 의 범위 — 움직인 물체가 남긴 옛 AO (같은 깊이의 바닥) 를 자른다
    float lo = raw, hi = raw;
    [unroll]
    for (int y = -1; y <= 1; ++y)
    {
        [unroll]
        for (int x = -1; x <= 1; ++x)
        {
            float v = gAoRaw.Load(int3(clamp(pix + int2(x, y), int2(0, 0), int2(gAoSize.xy) - 1), 0)).r;
            lo = min(lo, v);
            hi = max(hi, v);
        }
    }

    float result = raw;
    if (gTemporal.y > 0.5f)
    {
        float3 p = pz * ViewDirAt(pix);
        float4 prev = mul(float4(p, 1.0f), gCurViewToPrevClip);   // w = 지난 뷰의 깊이 (원근 투영 — 멈춰 있던 점이면)
        float2 uv = float2(prev.x / prev.w * 0.5f + 0.5f, -prev.y / prev.w * 0.5f + 0.5f);
        float expectZ = prev.w, tolerance = 0.03f * prev.w + 0.02f;
        if (gMotionInfo.x > 0.5f)
        {
            // 모션 벡터: 대표 픽셀의 속도로 지난 래스터 자리 (= 이번 래스터 uv − 속도 − 지터 차)
            uint w, h;
            gNormalDepthMap.GetDimensions(w, h);
            int2 rep = pix * (int)gAoSize.z;
            float2 uvRep = (float2(rep) + 0.5f) / float2(w, h);
            float2 uvObj = uvRep - gMotionVectors.Load(int3(rep, 0)).xy - gMotionInfo.yz;
            // 카메라만 되돌린 자리와 한 픽셀 넘게 다르면 움직이는 물체 — 지난 깊이를 모르니 이번 깊이로 느슨히
            if (any(abs(uvObj - uv) * float2(w, h) > 1.0f))
            {
                expectZ = pz;
                tolerance = 0.1f * pz + 0.05f;
            }
            uv = uvObj;
        }
        if (prev.w > 1e-3f && all(uv >= 0.0f) && all(uv <= 1.0f))
        {
            // 같은 면이었나 (가려졌다 드러난 곳 · 다른 물체면 버린다). 그 텍셀이 다른 면이면 둘레 3 x 3 에서 깊이가 가장 맞는 히스토리 —
            //  반 해상도 윤곽 텍셀은 지터마다 대표 픽셀이 앞 · 뒤 면을 오가 히스토리가 버려지고 매 프레임 새 잡음 (GTAO 의 짙은 접촉이 깜빡였다)
            const int2 hp = clamp(int2(uv * gAoSize.xy), int2(0, 0), int2(gAoSize.xy) - 1);
            float2 best = gAoHistory.Load(int3(hp, 0)).rg;
            float bestErr = abs(best.g - expectZ);
            if (bestErr >= tolerance)
            {
                [unroll]
                for (int j = -1; j <= 1; ++j)
                {
                    [unroll]
                    for (int i = -1; i <= 1; ++i)
                    {
                        const float2 h = gAoHistory.Load(int3(clamp(hp + int2(i, j), int2(0, 0), int2(gAoSize.xy) - 1), 0)).rg;
                        const float err = abs(h.g - expectZ);
                        if (err < bestErr)
                        {
                            bestErr = err;
                            best = h;
                        }
                    }
                }
            }
            if (bestErr < tolerance)
                result = lerp(raw, clamp(best.r, lo, hi), gTemporal.x);
        }
    }
    return float4(result, pz, 0.0f, 0.0f);
}

// 전체 해상도로: 둘레 AO 텍셀 4 개 (쌍선형 자리) 중 이 픽셀과 깊이 · 노멀이 비슷한 것만 — 앞 물체가 뒤의 AO 를 받지 않는다
float4 PS_Upsample(VertexOut pin) : SV_Target
{
    float4 nd = gNormalDepthMap.Load(int3(int2(pin.PosH.xy), 0));
    if (nd.w > 1e4f)
        return float4(1.0f, 0.0f, 0.0f, 0.0f);   // r = AO, gba = SSGI (Ssgi 가 채운다 — 없으면 0)
    float2 f = pin.PosH.xy / gAoSize.z - 0.5f;   // 계산 텍셀 좌표 (가운데 = 정수)
    float2 base = floor(f);
    float2 t = f - base;
    float sum = 0.0f, wsum = 0.0f, best = 1.0f, bestDz = 1e9f;
    [unroll]
    for (int j = 0; j <= 1; ++j)
    {
        [unroll]
        for (int i = 0; i <= 1; ++i)
        {
            int2 lp = clamp(int2(base) + int2(i, j), int2(0, 0), int2(gAoSize.xy) - 1);
            float4 lnd = NormalDepthAt(lp);
            float ao = gAoRaw.Load(int3(lp, 0)).r;
            float bw = (i ? t.x : 1.0f - t.x) * (j ? t.y : 1.0f - t.y);
            float dz = abs(lnd.w - nd.w) / max(nd.w, 1e-3f);
            float w = bw * saturate(1.0f - dz * 20.0f) * saturate(dot(lnd.xyz, nd.xyz));
            sum += ao * w;
            wsum += w;
            if (dz < bestDz) { bestDz = dz; best = ao; }
        }
    }
    return float4(wsum > 1e-4f ? sum / wsum : best, 0.0f, 0.0f, 0.0f);   // 모두 다른 면이면 가장 가까운 깊이의 것
}

// Volume 의 Samples = 슬라이스 × 쪽마다 걸음 (표본 = 2 × 슬라이스 × 걸음): Low 1 × 3 (6) · Medium 2 × 3 (12) · High 3 × 4 (24)
technique11 Ssao
{
    pass P0
    {
        SetVertexShader(CompileShader(vs_5_0, VS()));
        SetGeometryShader(NULL);
        SetPixelShader(CompileShader(ps_5_0, PS(2, 3)));
    }
}

technique11 SsaoLow
{
    pass P0
    {
        SetVertexShader(CompileShader(vs_5_0, VS()));
        SetGeometryShader(NULL);
        SetPixelShader(CompileShader(ps_5_0, PS(1, 3)));
    }
}

technique11 SsaoHigh
{
    pass P0
    {
        SetVertexShader(CompileShader(vs_5_0, VS()));
        SetGeometryShader(NULL);
        SetPixelShader(CompileShader(ps_5_0, PS(3, 4)));
    }
}

technique11 Temporal
{
    pass P0
    {
        SetVertexShader(CompileShader(vs_5_0, VS()));
        SetGeometryShader(NULL);
        SetPixelShader(CompileShader(ps_5_0, PS_Temporal()));
    }
}

technique11 Upsample
{
    pass P0
    {
        SetVertexShader(CompileShader(vs_5_0, VS()));
        SetGeometryShader(NULL);
        SetPixelShader(CompileShader(ps_5_0, PS_Upsample()));
    }
}
