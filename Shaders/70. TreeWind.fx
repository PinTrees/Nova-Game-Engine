//=============================================================================
// 70. TreeWind.fx — 차세대 식생 규격: 나무 본 바람 동역학 (GPU). Unreal 5.9 Dynamic Wind 와 같은 생각:
//  - 본마다 독립 스프링. 흔들림 (sway) = 바람 끌림에 반응하는 느린 휨 (관성 · 되튕김), 떨림 (flutter) = 소용돌이 떨어짐의 빠른 떨림
//  - 본은 매달린 것 전부의 질량 · 바람 넓이 · 압력 중심을 가진다 (TreeGenerator 의 FinishBones) → 줄기는 수관 전체의 무게 · 바람으로 휜다
//  - 체인 전체가 휘는 한계를 본 길이 몫으로 나눠 가진다 → 본이 3 개든 10 개든 가지는 같은 만큼 휜다
// 두 단계 (TreeRenderer 가 프레임마다 한 번):
//  1. SimulateCS: 칸 (나무 한 그루) × 본마다 한 스레드 — 휨 θ (회전 벡터, 본 축에 수직) · 각속도 ω 를 반 암시적 오일러로 (진동수에 맞춰 잘게)
//  2. PoseCS:     칸 × 본마다 — 뿌리까지 부모를 따라 관절 회전을 곱해 바인드 → 지금 자세 (3x4) 를 gBonePose 에 (44. TreeCommon.fx 의 TreeSkin 이 읽는다)
// 버퍼는 엔진의 다른 compute 처럼 RWByteAddressBuffer (GL · Vulkan · DX12 로 옮겨지는 꼴)
//=============================================================================

StructuredBuffer<float4> gBoneRest;    // 본마다 4 칸 (TreeRenderer 의 SkeletalWind 가 올린다):
                                       //  0: 관절 xyz (물체 공간 · 바인드), 부모 (-1 = 뿌리)
                                       //  1: 방향 xyz, 휘는 한계 (라디안)
                                       //  2: 압력 중심 - 관절 xyz, 관절 둘레 관성 모멘트 (kg·m²)
                                       //  3: 바람 넓이 (m²), 고유 진동수 (Hz), 감쇠비, 반지름 (m)
StructuredBuffer<float4> gSlotWind;    // 칸마다 2 칸: 0 = 물체 공간 바람 속도 xyz (m/s), 돌풍 위상 / 1 = 월드 x · z, 0, 0
RWByteAddressBuffer gBoneState;        // 칸 × 본마다 32 바이트: θ xyz + 떨림 위상 (바퀴), ω xyz + 0
RWByteAddressBuffer gBonePose;         // 칸 × 본마다 48 바이트: 3x4 행 셋

cbuffer cbTreeWind
{
    uint gBoneCount;
    uint gSlotCount;
    float gDt;            // 초 (CPU 가 1/30 이하로 자른다)
    float gTime;          // 초
    float4 gWindTune;     // x 휨 배율 (Response), y 강성 배율 (진동수에 곱한다), z 돌풍 (0 ~ 1), w 떨림 배율
};

static const float kAirDensity = 1.2f;   // kg/m³
static const float kTau = 6.2831853f;

float3 TwHash3(float n)
{
    return frac(sin(float3(n, n + 1.7f, n + 3.1f)) * 43758.5453f);
}

// 돌풍: 바람을 따라 흘러가는 넓은 띠 (가까운 나무가 함께 세졌다 약해진다). -1 ~ 1
float TwGust(float2 worldXZ, float2 windDirXZ, float speed, float t, float seed)
{
    const float along = dot(worldXZ, windDirXZ);
    const float s = t * 0.35f - along / max(speed * 6.0f, 1.0f);
    return sin(s * kTau * 0.21f + seed) * 0.6f + sin(s * kTau * 0.53f + seed * 1.7f) * 0.4f;
}

[numthreads(64, 1, 1)]
void SimulateCS(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= gBoneCount * gSlotCount)
        return;
    const uint slot = id.x / gBoneCount, bone = id.x % gBoneCount;
    const float4 r0 = gBoneRest[bone * 4u + 0u];
    const float4 r1 = gBoneRest[bone * 4u + 1u];
    const float4 r2 = gBoneRest[bone * 4u + 2u];
    const float4 r3 = gBoneRest[bone * 4u + 3u];
    const float4 w0 = gSlotWind[slot * 2u + 0u];
    const float4 w1 = gSlotWind[slot * 2u + 1u];
    const uint at = id.x * 32u;
    const float4 st0 = asfloat(gBoneState.Load4(at));
    const float4 st1 = asfloat(gBoneState.Load4(at + 16u));

    const float3 axis = r1.xyz;
    const float3 wind = w0.xyz;
    const float speed0 = length(wind);
    const float3 windDir = speed0 > 1e-4f ? wind / speed0 : float3(1.0f, 0.0f, 0.0f);

    // 이 본이 받는 바람: 넓은 돌풍 띠 × 본마다 작은 난류 (방향 · 세기 — 가지마다 엇박자로 흔들리게)
    const float3 hb = TwHash3((float)bone * 0.6180339f * 17.0f + 1.0f);
    const float gust = 1.0f + gWindTune.z * TwGust(w1.xy + r0.xz, normalize(windDir.xz + 1e-5f), speed0, gTime, w0.w);
    const float tt = gTime * (0.8f + hb.x * 0.9f);
    const float3 turb = float3(sin(tt * 2.1f + hb.y * kTau), 0.5f * sin(tt * 1.3f + hb.z * kTau), sin(tt * 1.7f + hb.x * kTau)) * (0.25f * gWindTune.z);
    const float3 v = wind * max(gust, 0.0f) + speed0 * turb;
    const float vlen = length(v);

    // 끌림: F = ½ ρ A |v|^0.6 v (Vogel 지수 — 잎이 바람에 눕혀져 v² 보다 덜 자란다). 토크 = 압력 중심 팔 × F, 비틀림 성분은 뺀다
    const float3 force = (0.5f * kAirDensity * r3.x * pow(max(vlen, 1e-4f), 0.6f)) * v;
    float3 torque = cross(r2.xyz, force);
    torque -= axis * dot(torque, axis);
    const float3 accelWind = torque / max(r2.w, 1e-6f) * gWindTune.x;

    // 스프링 · 감쇠: θ'' = a − ωn² θ − 2ζωn θ'. 진동수에 맞춰 잘게 나눠 (h·ωn < 0.35) 안정
    const float wn = kTau * r3.y * gWindTune.y;
    const float zeta = r3.z;
    const int steps = clamp((int)ceil(gDt * wn / 0.35f), 1, 16);
    const float h = gDt / (float)steps;
    float3 theta = st0.xyz, omega = st1.xyz;
    [loop] for (int s = 0; s < steps; ++s)
    {
        const float3 acc = accelWind - (wn * wn) * theta - (2.0f * zeta * wn) * omega;
        omega += acc * h;
        theta += omega * h;
    }
    theta -= axis * dot(theta, axis);
    omega -= axis * dot(omega, axis);
    // 휘는 한계: 넘으면 멈추고 바깥으로 가는 속도를 버린다
    const float lim = r1.w;
    const float tl = length(theta);
    if (tl > lim && tl > 1e-6f)
    {
        const float3 nrm = theta / tl;
        theta = nrm * lim;
        const float vo = dot(omega, nrm);
        if (vo > 0.0f)
            omega -= nrm * vo;
    }

    // 떨림 위상 (소용돌이 떨어짐 f = St · v / d, St ≈ 0.2): 풍속이 바뀌어도 이어지게 적분 (바퀴 단위)
    const float d = max(r3.w * 2.0f, 0.004f);
    const float ff = clamp(0.2f * vlen / d, 0.5f, 14.0f);
    const float phase = frac(st0.w + ff * gDt);
    gBoneState.Store4(at, asuint(float4(theta, phase)));
    gBoneState.Store4(at + 16u, asuint(float4(omega, 0.0f)));
}

// 회전 벡터 → 3x3 (로드리게스, 열 벡터 규약: v' = mul(R, v))
float3x3 TwRotation(float3 r)
{
    const float a = length(r);
    const float3 k = a > 1e-7f ? r / a : float3(0.0f, 1.0f, 0.0f);   // 각 0 이면 아무 축 (c = 1, s = 0 → 단위 행렬)
    const float c = cos(a), s = sin(a), C = 1.0f - c;
    return float3x3(c + k.x * k.x * C, k.x * k.y * C - k.z * s, k.x * k.z * C + k.y * s,
                    k.y * k.x * C + k.z * s, c + k.y * k.y * C, k.y * k.z * C - k.x * s,
                    k.z * k.x * C - k.y * s, k.z * k.y * C + k.x * s, c + k.z * k.z * C);
}

[numthreads(64, 1, 1)]
void PoseCS(uint3 id : SV_DispatchThreadID)
{
    if (id.x >= gBoneCount * gSlotCount)
        return;
    const uint slot = id.x / gBoneCount, bone = id.x % gBoneCount;
    const float3 wind = gSlotWind[slot * 2u].xyz;
    const float speed = length(wind);
    const float3 windDir = speed > 1e-4f ? wind / speed : float3(1.0f, 0.0f, 0.0f);
    // 떨림 크기: 풍속 3 → 20 m/s 에서 켜진다 (Unreal 의 Flutter Wind Ramp), 굵은 가지는 거의 떨지 않는다
    const float ramp = smoothstep(3.0f, 20.0f, speed);

    // 지금 자세 = A_뿌리 … A_부모 · A_본,  A_k(x) = R_k (x − J_k) + J_k  →  x' = M x + T
    float3x3 M = float3x3(1, 0, 0, 0, 1, 0, 0, 0, 1);
    float3 T = float3(0.0f, 0.0f, 0.0f);
    int k = (int)bone;
    [loop] for (int guard = 0; guard < 48 && k >= 0; ++guard)
    {
        const float4 k0 = gBoneRest[(uint)k * 4u + 0u];
        const float4 k1 = gBoneRest[(uint)k * 4u + 1u];
        const float4 k3 = gBoneRest[(uint)k * 4u + 3u];
        const float4 st = asfloat(gBoneState.Load4((slot * gBoneCount + (uint)k) * 32u));
        float3 rot = st.xyz;
        // 떨림: 본과 바람 둘 다에 수직인 축으로 작은 각 (위상의 기본 + 두 배 진동 — 바퀴가 돌아도 이어진다)
        float3 fAxis = cross(k1.xyz, windDir);
        const float fl = length(fAxis);
        fAxis = fl > 1e-4f ? fAxis / fl : float3(0.0f, 0.0f, 0.0f);
        const float wave = sin(st.w * kTau) * 0.7f + sin(st.w * 2.0f * kTau + 1.3f) * 0.3f;
        rot += fAxis * (0.12f * gWindTune.w * ramp * exp(-k3.w / 0.015f) * wave);
        const float3x3 R = TwRotation(rot);
        const float3 J = k0.xyz;
        M = mul(R, M);
        T = mul(R, T - J) + J;
        k = (int)round(k0.w);
    }
    const uint at = id.x * 48u;
    gBonePose.Store4(at, asuint(float4(M[0], T.x)));
    gBonePose.Store4(at + 16u, asuint(float4(M[1], T.y)));
    gBonePose.Store4(at + 32u, asuint(float4(M[2], T.z)));
}

technique11 TreeWindSimulateTech { pass P0 { SetComputeShader(CompileShader(cs_5_0, SimulateCS())); } }
technique11 TreeWindPoseTech { pass P0 { SetComputeShader(CompileShader(cs_5_0, PoseCS())); } }
