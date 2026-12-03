#include "pch.h"
#include "TreeGenerator.h"
#include <random>
#include <execution>
#include <DirectXPackedVector.h>
#include "TreeTextures.h"
#include "PlantLibrary.h"

using json = nlohmann::json;

// ================================================================== 프리셋 (PlantLibrary — 기후대별 종 100 여 개, 처음 12 개는 예전 프리셋 번호 그대로)
const char* const* TreeParams::PresetNames(int& count)
{
	return PlantLibrary::Names(count);
}

void TreeParams::ApplyPreset(int preset)
{
	const int seed = Seed;
	const PlantLibrary::Species* sp = PlantLibrary::At(preset);
	*this = sp ? sp->Desc.Params : TreeParams();
	Seed = seed;
}

// ================================================================== 저장
json TreeParams::ToJson() const
{
	json j;
	j["seed"] = Seed;
	j["height"] = Height; j["radius"] = Radius; j["tipRadius"] = TipRadius; j["flare"] = Flare; j["gnarl"] = Gnarl; j["lean"] = Lean;
	j["radialSegments"] = RadialSegments; j["crown"] = (int)CrownShape;
	j["levels"] = Levels;
	json levels = json::array();
	for (const Level& l : L)
		levels.push_back({ { "count", l.Count }, { "start", l.Start }, { "angle", l.Angle }, { "angleVariance", l.AngleVariance },
			{ "length", l.Length }, { "lengthVariance", l.LengthVariance }, { "gravity", l.Gravity }, { "up", l.Up },
			{ "radius", l.Radius }, { "gnarl", l.Gnarl } });
	j["branches"] = levels;
	j["leafShape"] = (int)Leaf; j["leafCards"] = LeafCards; j["leavesPerCard"] = LeavesPerCard;
	j["leafCardSize"] = LeafCardSize; j["leafStart"] = LeafStart;
	// 새 값은 기본이 아닐 때만 (예전 나무의 MeshKey · 저장이 그대로)
	if (Shape != Form::Tree) j["form"] = (int)Shape;
	if (CardSegments != 1) j["cardSegments"] = CardSegments;
	if (Droop != 0.0f) j["droop"] = Droop;
	if (CardSpread != 45.0f) j["cardSpread"] = CardSpread;
	if (FlowerPetals > 0)
	{
		j["flowerPetals"] = FlowerPetals; j["flowerCards"] = FlowerCards; j["flowerSize"] = FlowerSize;
	}
	if (Stems > 0) j["stems"] = Stems;
	if (Skeletal) j["skeletal"] = true;
	if (Procedural() && LeafStyle != ProcLeaf::Oak) j["leafStyle"] = (int)LeafStyle;
	if (ProcSurface) j["procSurface"] = true;
	if (Skeletal && Arrangement != LeafArrangement::Auto) j["leafArrangement"] = (int)Arrangement;
	return j;
}

void TreeParams::FromJson(const json& j)
{
	Seed = j.value("seed", Seed);
	Height = j.value("height", Height); Radius = j.value("radius", Radius); TipRadius = j.value("tipRadius", TipRadius);
	Flare = j.value("flare", Flare); Gnarl = j.value("gnarl", Gnarl); Lean = j.value("lean", Lean);
	RadialSegments = j.value("radialSegments", RadialSegments); CrownShape = (Crown)j.value("crown", (int)CrownShape);
	Levels = j.value("levels", Levels);
	if (j.contains("branches") && j["branches"].is_array())
		for (int i = 0; i < 3 && i < (int)j["branches"].size(); ++i)
		{
			const json& b = j["branches"][i];
			Level& l = L[i];
			l.Count = b.value("count", l.Count); l.Start = b.value("start", l.Start); l.Angle = b.value("angle", l.Angle);
			l.AngleVariance = b.value("angleVariance", l.AngleVariance); l.Length = b.value("length", l.Length);
			l.LengthVariance = b.value("lengthVariance", l.LengthVariance); l.Gravity = b.value("gravity", l.Gravity);
			l.Up = b.value("up", l.Up); l.Radius = b.value("radius", l.Radius); l.Gnarl = b.value("gnarl", l.Gnarl);
		}
	Leaf = (LeafShape)j.value("leafShape", (int)Leaf); LeafCards = j.value("leafCards", LeafCards);
	LeavesPerCard = j.value("leavesPerCard", LeavesPerCard); LeafCardSize = j.value("leafCardSize", LeafCardSize);
	LeafStart = j.value("leafStart", LeafStart);
	Shape = (Form)std::clamp(j.value("form", (int)Shape), 0, kForms - 1);
	CardSegments = j.value("cardSegments", CardSegments); Droop = j.value("droop", Droop); CardSpread = j.value("cardSpread", CardSpread);
	FlowerPetals = j.value("flowerPetals", FlowerPetals); FlowerCards = j.value("flowerCards", FlowerCards); FlowerSize = j.value("flowerSize", FlowerSize);
	Stems = j.value("stems", Stems);
	Skeletal = j.value("skeletal", Skeletal);
	LeafStyle = (ProcLeaf)std::clamp(j.value("leafStyle", 0), 0, kProcLeaves - 1);   // 없으면 Oak (저장은 Oak 가 아닐 때만)
	Arrangement = (LeafArrangement)std::clamp(j.value("leafArrangement", 0), 0, kLeafArrangements - 1);
	ProcSurface = j.value("procSurface", false);
}

// ================================================================== 생성
namespace
{
	constexpr int kMaxBranches = 4000;
	constexpr int kMaxBranchesSkeletal = 8000;   // 차세대 규격: 잔가지가 많아야 수관이 찬다 (본 수도 그만큼 — GPU 시뮬레이션)
	constexpr int kMaxLeafCards = 12000;
	constexpr int kMaxLeafCardsSkeletal = 200000;  // Skeletal: 카드 하나 = 잎 하나 (6 정점 · 4 삼각형)

	struct Rng
	{
		std::mt19937 Engine;
		explicit Rng(int seed) : Engine((uint32_t)seed * 2654435761u + 12345u) {}
		float U() { return std::uniform_real_distribution<float>(0.0f, 1.0f)(Engine); }
		float S() { return U() * 2.0f - 1.0f; }
	};

	XMVECTOR Perpendicular(FXMVECTOR d)
	{
		const XMVECTOR a = fabsf(XMVectorGetY(d)) < 0.9f ? XMVectorSet(0, 1, 0, 0) : XMVectorSet(1, 0, 0, 0);
		return XMVector3Normalize(XMVector3Cross(d, a));
	}

	// Weber-Penn 수관 모양: r = 1 이면 수관 아래, 0 이면 꼭대기 → 가지 길이 비율
	float CrownRatio(TreeParams::Crown c, float r)
	{
		switch (c)
		{
		case TreeParams::Crown::Conical: return 0.2f + 0.8f * r;
		case TreeParams::Crown::Spherical: return 0.2f + 0.8f * sinf(XM_PI * r);
		case TreeParams::Crown::Hemispherical: return 0.2f + 0.8f * sinf(XM_PIDIV2 * r);
		case TreeParams::Crown::Cylindrical: return 1.0f;
		case TreeParams::Crown::TaperedCylindrical: return 0.5f + 0.5f * r;
		case TreeParams::Crown::Flame: return r <= 0.7f ? r / 0.7f : (1.0f - r) / 0.3f;
		case TreeParams::Crown::InverseConical: return 1.0f - 0.8f * r;
		}
		return 1.0f;
	}

	struct Node
	{
		XMFLOAT3 Pos;
		XMFLOAT3 Dir;
		float Radius;
		float Dist;   // 가지 시작에서의 거리 (m)
	};

	// 가지가 물려받는 바람 값 (붙은 지점의 부모 흔들림 → 관절이 떨어지지 않는다)
	struct WindInfo
	{
		float W1Base = 0.0f, Phase1 = 0.0f;
		float W2Base = 0.0f, Phase2 = 0.0f;
	};

	XMFLOAT3 F3(FXMVECTOR v) { XMFLOAT3 f; XMStoreFloat3(&f, v); return f; }

	// 가지 하나의 본 체인 (Skeletal): 마디 i 가 어느 본에 붙는지, 관절 근처는 앞 본과 섞는다
	struct BoneSpan
	{
		int First = -1;              // 첫 본 번호 (-1 = 본 없음)
		int Parent = -1;             // 첫 본의 부모 (붙은 지점의 부모 가지 본)
		std::vector<int> Start;      // 본 k = 마디 Start[k] ~ Start[k + 1]
		int Count() const { return (int)Start.size() - 1; }
		int Local(int node) const
		{
			int k = 0;
			while (k + 1 < Count() && node >= Start[k + 1])
				++k;
			return k;
		}
		int Of(int node) const { return First < 0 ? 0 : First + Local(node); }
		// 정점 묶음 (본, 다른 본, 본 가중, 0): 관절 뒤 40 % 는 앞 본 (첫 본이면 부모 가지 본) 과 반씩에서 시작해 부드럽게 넘어간다
		XMFLOAT4 Skin(int node) const
		{
			const int k = Local(node);
			const int self = First + k;
			const int other = k > 0 ? self - 1 : Parent;
			if (other < 0)
				return XMFLOAT4((float)self, (float)self, 1.0f, 0.0f);
			const float u = (float)(node - Start[k]) / (float)(std::max)(1, Start[k + 1] - Start[k]);
			const float s = std::clamp(u / 0.4f, 0.0f, 1.0f);
			return XMFLOAT4((float)self, (float)other, 0.5f + 0.5f * s * s * (3.0f - 2.0f * s), 0.0f);
		}
	};

	struct Builder
	{
		const TreeParams& P;
		TreeMeshData& M;
		Rng R;
		Rng LR;   // Skeletal 잎 (AddLeavesSkeletal) 만의 난수 — 잎 수 · 크기를 바꿔도 가지 모양이 그대로
		std::vector<TreeVertex> LeafV;
		std::vector<uint32_t> LeafI;
		std::vector<XMFLOAT3> LeafNormals;   // 카드 평면 법선 (나중에 수관 구 쪽으로 굽힌다)
		// Skeletal: 본마다 잎 넓이 · 넓이 가중 위치 합, 가지 (체인) 목록 — FinishBones 가 질량 · 바람 넓이 · 진동수로
		std::vector<float> BoneLeafArea;
		std::vector<XMFLOAT3> BoneLeafCenter;
		std::vector<XMFLOAT4> LeafSplat;   // 잎마다 xyz 가운데, w 넓이 (m²) — 수관 빛 부피 (BuildCrownVolume)
		struct Chain { int First = 0, Count = 0, Level = 0; float Length = 0.0f, Radius = 0.0f; };
		std::vector<Chain> Chains;

		int Lod = 0;   // 1 = 가지 링·잔가지·잎 카드를 줄인 중간 단계 (난수 순서는 그대로 → 모양이 같다)

		// Skeletal (차세대 규격, 새 종이라 저장된 모양이 없다): 가지 난수를 2 만큼 밀어 seed 1 (기본) 이 고른 참나무 꼴 — 둥근 수관 · 보이는 줄기
		//  (밀기 전 seed 1 은 가장 낮고 긴 가지 하나가 한쪽으로 뻗었다)
		Builder(const TreeParams& p, TreeMeshData& m, int lod) : P(p), M(m), R(p.Skeletal ? p.Seed + 2 : p.Seed), LR(p.Seed * 7919 + 101), Lod(lod) {}

		// 가지 가중치: 1차 가지는 끝으로 갈수록 크게, 길이가 길수록 크게
		static float Weight1(float t, float length) { return powf(t, 1.5f) * (std::min)(1.0f, length / 4.0f); }
		static float Weight2(float t, float length) { return powf(t, 1.5f) * (std::min)(1.0f, length / 1.5f); }

		void Winds(int level, float t, float length, const WindInfo& wi, float& w1, float& w2) const
		{
			w1 = level == 0 ? 0.0f : (level == 1 ? Weight1(t, length) : wi.W1Base);
			w2 = level <= 1 ? 0.0f : wi.W2Base + Weight2(t, length);
		}

		// 삼각형 앞면(시계 방향)이 기준 법선을 향하도록
		void AddTri(std::vector<uint32_t>& idx, const std::vector<TreeVertex>& verts, uint32_t a, uint32_t b, uint32_t c, FXMVECTOR refNormal)
		{
			const XMVECTOR pa = XMLoadFloat3(&verts[a].Pos), pb = XMLoadFloat3(&verts[b].Pos), pc = XMLoadFloat3(&verts[c].Pos);
			const XMVECTOR n = XMVector3Cross(XMVectorSubtract(pb, pa), XMVectorSubtract(pc, pa));
			if (XMVectorGetX(XMVector3Dot(n, refNormal)) < 0.0f)
				std::swap(b, c);
			idx.push_back(a); idx.push_back(b); idx.push_back(c);
		}

		// parentBone (Skeletal): 이 가지가 붙은 부모 가지 본 (줄기 = -1)
		void Grow(int level, XMVECTOR start, XMVECTOR dir, float length, float r0, float r1, const WindInfo& wi, int parentBone = -1)
		{
			if (M.BranchCount >= (P.Skeletal ? kMaxBranchesSkeletal : kMaxBranches) || length < 0.02f)
				return;
			M.BranchCount++;

			const bool skel = P.Skeletal;
			const TreeParams::Level* lp = level > 0 ? &P.L[level - 1] : nullptr;
			// Skeletal: 마디를 촘촘히 (본 관절 근처가 부드럽게 휘고, 판근 · 가지 목이 매끈하게)
			const float segLen = skel ? (level == 0 ? 0.25f : (level == 1 ? 0.2f : (level == 2 ? 0.12f : 0.08f)))
				: (level == 0 ? 0.35f : (level == 1 ? 0.25f : 0.15f));
			const int segs = std::clamp((int)ceilf(length / segLen), skel ? 4 : 3, skel ? 64 : 40);
			const float gnarl = lp ? lp->Gnarl : P.Gnarl;
			const float gravity = lp ? lp->Gravity : 0.0f;
			const float up = lp ? lp->Up : 0.0f;
			const float step = length / segs;

			// ---- 경로: 무작위 휘어짐 + 처짐(중력) + 위로 향함
			std::vector<Node> nodes(segs + 1);
			XMVECTOR pos = start;
			XMVECTOR d = XMVector3Normalize(dir);
			for (int i = 0; i <= segs; ++i)
			{
				const float t = (float)i / segs;
				float r = r0 + (r1 - r0) * t;
				if (level == 0)
					r *= 1.0f + P.Flare * expf(-(t * length) / 0.55f);   // 뿌리 쪽 퍼짐
				else if (skel)
					r *= 1.0f + 0.6f * expf(-(t * length) / (std::max)(r0 * 3.0f, 0.01f));   // 가지 목: 부모에서 나오는 곳이 퍼진다
				nodes[i] = { F3(pos), F3(d), r, t * length };
				if (i == segs)
					break;
				pos = XMVectorAdd(pos, XMVectorScale(d, step));
				const XMVECTOR wobble = XMVectorSet(R.S(), R.S() * 0.5f, R.S(), 0.0f);
				d = XMVectorAdd(d, XMVectorScale(wobble, gnarl * 0.35f));
				d = XMVectorAdd(d, XMVectorSet(0.0f, (up - gravity) * 2.0f * step / length, 0.0f, 0.0f));
				d = XMVector3Normalize(d);
			}

			// ---- 본 체인 (Skeletal): 줄기 3 ~ 8 · 1 단계 2 ~ 4 · 그 아래 1 ~ 2 개 (길이에 따라). LOD 와 상관없이 같다 — LOD1 이 LOD0 의 시뮬레이션을 쓴다
			BoneSpan span;
			if (skel)
			{
				const int want = level == 0 ? std::clamp((int)lroundf(length / 1.6f), 3, 8)
					: (level == 1 ? std::clamp((int)lroundf(length / 1.3f), 2, 4) : (level == 2 && length > 0.9f ? 2 : 1));
				const int count = (std::min)(want, segs);
				span.First = (int)M.Bones.size();
				span.Parent = parentBone;
				span.Start.resize(count + 1);
				for (int k = 0; k <= count; ++k)
					span.Start[k] = k * segs / count;
				for (int k = 0; k < count; ++k)
				{
					const Node& a = nodes[span.Start[k]];
					const Node& e = nodes[span.Start[k + 1]];
					TreeBone bone;
					bone.Joint = a.Pos;
					const XMVECTOR seg = XMVectorSubtract(XMLoadFloat3(&e.Pos), XMLoadFloat3(&a.Pos));
					bone.Length = (std::max)(1e-3f, XMVectorGetX(XMVector3Length(seg)));
					bone.Dir = F3(XMVectorScale(seg, 1.0f / bone.Length));
					bone.Radius = a.Radius;
					bone.Level = level;
					bone.Parent = k == 0 ? parentBone : span.First + k - 1;
					M.Bones.push_back(bone);
				}
				Chains.push_back({ span.First, count, level, length, r0 });
			}

			// ---- 관(링을 이은 원통). 링 방향은 평행 이동으로 이어 비틀림이 없게
			//  LOD1: 링 변을 줄이고 짧은 잔가지(0.6 m 미만)는 그리지 않는다 (난수를 쓰지 않는 부분이라 모양은 그대로)
			const bool emitBark = Lod == 0 || level <= 1 || length >= 0.6f;
			if (emitBark)
			{
			const int sides = skel
				? (Lod == 0 ? (level == 0 ? (std::max)(20, P.RadialSegments) : (level == 1 ? 10 : (level == 2 ? 6 : 4)))
					: (level == 0 ? 10 : (level == 1 ? 6 : (level == 2 ? 4 : 3))))
				: (Lod == 0
					? (level == 0 ? (std::max)(5, P.RadialSegments) : (level == 1 ? (std::max)(4, P.RadialSegments * 2 / 3) : 4))
					: (level == 0 ? (std::max)(5, P.RadialSegments / 2) : (level == 1 ? 4 : 3)));
			// 뿌리 판근 (Skeletal 줄기): 밑동 근처에서 각도마다 도드라진 뿌리 몇 갈래 (모양 난수와 따로 — 같은 seed 면 같은 뿌리)
			float lobeAngle[8] = {}, lobeAmount[8] = {};
			int lobes = 0;
			if (skel && level == 0 && P.Stems <= 1)   // 덤불 (줄기 여럿) 은 판근 없이
			{
				Rng rr(P.Seed * 31 + 7);
				lobes = 5 + (int)(rr.U() * 3.0f);
				for (int l = 0; l < lobes; ++l)
				{
					lobeAngle[l] = XM_2PI * (l + 0.3f * rr.S()) / lobes;
					lobeAmount[l] = 0.5f + 0.7f * rr.U();
				}
			}
			const uint32_t base = (uint32_t)M.Vertices.size();
			XMVECTOR n = Perpendicular(XMLoadFloat3(&nodes[0].Dir));
			const float ao = level == 0 ? 1.0f : (level == 1 ? 0.9f : 0.8f);
			for (int i = 0; i <= segs; ++i)
			{
				const XMVECTOR di = XMLoadFloat3(&nodes[i].Dir);
				n = XMVector3Normalize(XMVectorSubtract(n, XMVectorScale(di, XMVectorGetX(XMVector3Dot(n, di)))));
				const XMVECTOR b = XMVector3Cross(di, n);
				const float t = (float)i / segs;
				float w1, w2;
				Winds(level, t, length, wi, w1, w2);
				for (int k = 0; k <= sides; ++k)
				{
					const float a = XM_2PI * k / sides;
					const XMVECTOR off = XMVectorAdd(XMVectorScale(n, cosf(a)), XMVectorScale(b, sinf(a)));
					float radius = nodes[i].Radius;
					if (lobes > 0)
					{
						float bump = 0.0f;
						for (int l = 0; l < lobes; ++l)
						{
							const float c = cosf(a - lobeAngle[l]);
							if (c > 0.0f)
								bump += lobeAmount[l] * powf(c, 8.0f);
						}
						radius *= 1.0f + 0.55f * expf(-nodes[i].Dist / 0.4f) * bump;
					}
					TreeVertex v = {};
					v.Pos = F3(XMVectorAdd(XMLoadFloat3(&nodes[i].Pos), XMVectorScale(off, radius)));
					v.Normal = F3(off);
					v.UV = XMFLOAT2((float)k / sides, nodes[i].Dist);
					v.Wind = skel ? span.Skin(i) : XMFLOAT4(0.0f, w1, w2, 0.0f);
					v.Axis = XMFLOAT4(nodes[i].Dir.x, nodes[i].Dir.y, nodes[i].Dir.z, ao * (level == 0 ? (0.75f + 0.25f * (std::min)(1.0f, nodes[i].Dist / 1.5f)) : 1.0f));
					v.Phase = XMFLOAT4(wi.Phase1, wi.Phase2, 0.0f, r0);   // w = 밑동 반지름 (수피 무늬 칸 수)
					M.Vertices.push_back(v);
				}
			}
			// 판근이 있으면 법선을 실제 면에서 다시 (둘레 · 길이 방향 이웃으로)
			if (lobes > 0)
			{
				auto at = [&](int ii, int kk) { kk = (kk % sides + sides) % sides; return XMLoadFloat3(&M.Vertices[base + ii * (sides + 1) + kk].Pos); };
				for (int i = 0; i <= segs; ++i)
					for (int k = 0; k <= sides; ++k)
					{
						const XMVECTOR around = XMVectorSubtract(at(i, k + 1), at(i, k - 1));
						const XMVECTOR along = XMVectorSubtract(at((std::min)(i + 1, segs), k), at((std::max)(i - 1, 0), k));
						XMVECTOR nn = XMVector3Cross(along, around);
						if (XMVectorGetX(XMVector3LengthSq(nn)) < 1e-12f)
							continue;
						nn = XMVector3Normalize(nn);
						TreeVertex& tv = M.Vertices[base + i * (sides + 1) + k];
						if (XMVectorGetX(XMVector3Dot(nn, XMLoadFloat3(&tv.Normal))) < 0.0f)
							nn = XMVectorNegate(nn);
						tv.Normal = F3(nn);
					}
			}
			for (int i = 0; i < segs; ++i)
				for (int k = 0; k < sides; ++k)
				{
					const uint32_t a = base + i * (sides + 1) + k, bb = a + 1, c = a + (sides + 1), dd = c + 1;
					const XMVECTOR ref = XMLoadFloat3(&M.Vertices[a].Normal);
					AddTri(M.Indices, M.Vertices, a, c, bb, ref);
					AddTri(M.Indices, M.Vertices, bb, c, dd, ref);
				}
			// 끝 마개 (가지 끝이 뚫려 보이지 않게)
			{
				const Node& last = nodes[segs];
				TreeVertex tip = M.Vertices.back();
				const XMVECTOR ld = XMLoadFloat3(&last.Dir);
				tip.Pos = F3(XMVectorAdd(XMLoadFloat3(&last.Pos), XMVectorScale(ld, last.Radius * 0.6f)));
				tip.Normal = last.Dir;
				const uint32_t tipIndex = (uint32_t)M.Vertices.size();
				M.Vertices.push_back(tip);
				const uint32_t ring = base + segs * (sides + 1);
				for (int k = 0; k < sides; ++k)
					AddTri(M.Indices, M.Vertices, ring + k, ring + k + 1, tipIndex, ld);
			}
			}   // emitBark

			// ---- 자식 가지
			if (level < P.Levels)
			{
				const TreeParams::Level& cl = P.L[level];
				for (int c = 0; c < cl.Count; ++c)
				{
					const float u = std::clamp((c + 0.5f + R.S() * 0.35f) / (float)cl.Count, 0.0f, 1.0f);
					const float tA = cl.Start + (1.0f - cl.Start) * u;
					const float fi = tA * segs;
					const int i0 = (std::min)((int)fi, segs - 1);
					const float fr = fi - i0;
					const XMVECTOR p = XMVectorLerp(XMLoadFloat3(&nodes[i0].Pos), XMLoadFloat3(&nodes[i0 + 1].Pos), fr);
					const XMVECTOR pd = XMVector3Normalize(XMVectorLerp(XMLoadFloat3(&nodes[i0].Dir), XMLoadFloat3(&nodes[i0 + 1].Dir), fr));
					const float pr = nodes[i0].Radius + (nodes[i0 + 1].Radius - nodes[i0].Radius) * fr;

					// 황금각으로 돌아가며 붙인다 (잎차례처럼 고르게 퍼짐)
					const float az = XMConvertToRadians(c * 137.5f + R.S() * 20.0f);
					const XMVECTOR n0 = Perpendicular(pd);
					const XMVECTOR b0 = XMVector3Cross(pd, n0);
					const XMVECTOR side = XMVectorAdd(XMVectorScale(n0, cosf(az)), XMVectorScale(b0, sinf(az)));
					const float angle = XMConvertToRadians(cl.Angle + R.S() * cl.AngleVariance);
					const XMVECTOR cd = XMVector3Normalize(XMVectorAdd(XMVectorScale(pd, cosf(angle)), XMVectorScale(side, sinf(angle))));

					float len = length * cl.Length * (1.0f + R.S() * cl.LengthVariance);
					if (level == 0)
						len *= CrownRatio(P.CrownShape, std::clamp((1.0f - tA) / (std::max)(0.01f, 1.0f - cl.Start), 0.0f, 1.0f));
					else
						len *= 1.0f - 0.5f * tA;   // 부모 끝쪽일수록 짧게
					const float cr0 = (std::min)(pr * cl.Radius, pr * 0.9f);
					const float cr1 = (std::max)(cr0 * 0.2f, 0.003f);

					WindInfo cw;
					if (level == 0)
					{
						cw.Phase1 = R.U();
						cw.Phase2 = R.U();
					}
					else if (level == 1)
					{
						cw.W1Base = Weight1(tA, length);
						cw.Phase1 = wi.Phase1;
						cw.Phase2 = R.U();
					}
					else
					{
						cw.W1Base = wi.W1Base;
						cw.Phase1 = wi.Phase1;
						cw.W2Base = wi.W2Base + Weight2(tA, length);
						cw.Phase2 = wi.Phase2;
					}
					if (skel)
					{
						// 가지 목: 부모 관 안쪽 (반지름 70 %) 에서 시작해 퍼지며 나온다 → 이음매가 보이지 않는다. 첫 본은 붙은 곳의 부모 본에 매단다
						const XMVECTOR inner = XMVectorSubtract(p, XMVectorScale(cd, pr * 0.7f));
						Grow(level + 1, inner, cd, len + pr * 0.7f, cr0, cr1, cw, span.Of(i0));
					}
					else
						Grow(level + 1, p, cd, len, cr0, cr1, cw);
				}
			}

			// ---- 잎 (마지막 단계 가지)
			if (P.Shape == TreeParams::Form::Palm && level == 0)
				AddCrown(nodes, segs, length);
			else if (level == P.Levels)
			{
				if (skel)
					AddLeavesSkeletal(nodes, segs, span, wi);
				else
					AddLeaves(nodes, segs, level, length, wi);
			}
			else if (skel && level == P.Levels - 1 && level > 0)
			{
				// 침엽수: 잔가지가 붙은 가지도 바깥 쪽은 바늘잎으로 덮인다 (가문비 = 바깥 70 % 를 빗으로, 소나무 = 끝 30 % 에 다발)
				if (P.LeafStyle == TreeParams::ProcLeaf::Spruce)
					AddNeedleCombs(nodes, segs, span, wi, 0.3f, P.LeafCards * 4);
				else if (P.LeafStyle == TreeParams::ProcLeaf::Pine)
					AddNeedleTufts(nodes, segs, span, wi, 0.7f, P.LeafCards);
			}
			else if (skel && level == P.Levels - 2 && level > 0 && P.LeafStyle == TreeParams::ProcLeaf::Spruce)
				AddNeedleCombs(nodes, segs, span, wi, 0.6f, P.LeafCards * 6);   // 가문비 굵은 가지 끝 40 % (가지 끝이 바늘잎 끝순)
		}

		// ---- Skeletal 잎: 카드 하나 = 잎 하나. 잔가지 끝으로 몰리며 (참나무는 새순 끝에 잎이 모인다) 어긋나기 (137.5°) 로 돌고,
		//  수관 바깥 · 위를 보며 끝이 처진다 (옆에서 봐도 잎면이 보이게 — 위만 보면 옆에서 잎이 모서리로 보여 성겨 보였다)
		void AddLeavesSkeletal(const std::vector<Node>& nodes, int segs, const BoneSpan& span, const WindInfo& wi)
		{
			if (P.LeafStyle == TreeParams::ProcLeaf::Pine)
			{
				AddNeedleTufts(nodes, segs, span, wi);
				return;
			}
			if (P.LeafStyle == TreeParams::ProcLeaf::Spruce)
			{
				AddNeedleCombs(nodes, segs, span, wi);
				return;
			}
			switch (ArrangementOf())
			{
			case TreeParams::LeafArrangement::TwoRanked:
			case TreeParams::LeafArrangement::Spiral: AddLeavesAlternate(nodes, segs, span, wi); return;
			case TreeParams::LeafArrangement::Opposite: AddLeavesOpposite(nodes, segs, span, wi); return;
			default: break;
			}
			// 잎 뭉치 (로제트): 새순 끝 하나 + 순을 따라 몇 개 (끝 쪽으로 몰림), 뭉치마다 잎 5 ~ 9 장이 순 둘레로 퍼진다.
			//  한 줄로 늘어선 잎은 고사리 · 물푸레 같은 깃꼴로 보였다 — 참나무는 짧은 순 끝에 잎이 모인다
			const int count = P.LeafCards;
			const int clusters = (std::max)(1, (int)lroundf(count / 7.0f));
			const XMVECTOR crownCenter = XMVectorSet(0.0f, P.Height * 0.62f, 0.0f, 0.0f);
			int c = 0;
			for (int k = 0; k < clusters && c < count && M.LeafCardCount < kMaxLeafCardsSkeletal; ++k)
			{
				// 뭉치 자리: 마지막 뭉치 = 순 끝, 나머지는 LeafStart ~ 끝 사이 (끝 쪽으로 몰림)
				const float uk = clusters == 1 ? 1.0f : (float)k / (float)(clusters - 1);
				const float tk = std::clamp(P.LeafStart + (1.0f - P.LeafStart) * powf(uk, 0.55f) + LR.S() * 0.03f, 0.0f, 1.0f);
				const int inCluster = k == clusters - 1 ? (count - c) : (std::min)(count - c, 5 + (int)(LR.U() * 4.0f));
				const float az0 = LR.U() * XM_2PI;
				for (int j = 0; j < inCluster && M.LeafCardCount < kMaxLeafCardsSkeletal; ++j, ++c)
				{
				const float tl = tk;
				const float fi = tl * segs;
				const int i0 = (std::min)((int)fi, segs - 1);
				const float fr = fi - i0;
				const XMVECTOR p = XMVectorLerp(XMLoadFloat3(&nodes[i0].Pos), XMLoadFloat3(&nodes[i0 + 1].Pos), fr);
				const XMVECTOR d = XMVector3Normalize(XMVectorLerp(XMLoadFloat3(&nodes[i0].Dir), XMLoadFloat3(&nodes[i0 + 1].Dir), fr));
				const float az = az0 + XM_2PI * (j + 0.35f * LR.S()) / (float)inCluster;
				const XMVECTOR n0 = Perpendicular(d);
				const XMVECTOR side = XMVectorAdd(XMVectorScale(n0, cosf(az)), XMVectorScale(XMVector3Cross(d, n0), sinf(az)));
				// 끝 뭉치는 순 방향에서 덜 벌어지고 (앞으로), 순 중간 뭉치는 옆으로 넓게
				const float tilt = (k == clusters - 1 ? 0.55f : 1.0f) + LR.S() * 0.3f;
				const XMVECTOR leafDir = XMVector3Normalize(XMVectorAdd(XMVectorAdd(XMVectorScale(d, cosf(tilt)), XMVectorScale(side, sinf(tilt))), XMVectorSet(0, 0.3f, 0, 0)));
				// 잎몸은 수관 바깥과 위 (빛) 사이를 보고, 조금씩 비틀린다
				const XMVECTOR outward = XMVector3Normalize(XMVectorAdd(XMVectorSubtract(p, crownCenter), XMVectorSet(0, 0.01f, 0, 0)));
				const XMVECTOR ref = XMVector3Normalize(XMVectorAdd(XMVectorAdd(XMVectorScale(outward, 0.75f), XMVectorSet(0, 0.55f, 0, 0)), XMVectorScale(side, 0.25f)));
				XMVECTOR face = XMVectorSubtract(ref, XMVectorScale(leafDir, XMVectorGetX(XMVector3Dot(ref, leafDir))));
				face = XMVectorGetX(XMVector3LengthSq(face)) < 1e-6f ? Perpendicular(leafDir) : XMVector3Normalize(face);
				const float roll = LR.S() * 0.6f;
				face = XMVector3Normalize(XMVectorAdd(XMVectorScale(face, cosf(roll)), XMVectorScale(XMVector3Cross(leafDir, face), sinf(roll))));
				float size = P.LeafCardSize * (0.75f + 0.5f * LR.U());
				const float seed = LR.U();
				const float droop = 0.15f + 0.3f * LR.U();
				// LOD1: 세 잎 중 하나, 대신 크게 (난수는 모두 쓴 뒤에 건너뛴다)
				if (Lod > 0)
				{
					if (c % 3 != 0)
						continue;
					size *= 1.55f;
				}
				float aspect, fold, coverage;
				LeafCardShape(aspect, fold, coverage);
				EmitLeafSkeletal(XMVectorAdd(p, XMVectorScale(side, nodes[i0].Radius)), leafDir, face, size, seed, droop, span.Of(i0), wi, aspect, fold, coverage, 1.0f);
				}
			}
		}

		// 잎 하나: 잎맥을 따라 접힌 (V) 3 x 2 정점 (삼각형 4 개 — 잎이 10 만 장 가까이라 가볍게), 끝은 처진 쪽으로 기운다.
		//  uv x = 폭 0 ~ 1 (0.5 = 잎맥), y = 0 잎자루 → 1 끝 (셰이더 TreeLeafProcedural 이 모양을 식으로)
		// 넓은 잎 꼴의 카드: 폭 / 길이 (셰이더의 잎 모양과 같게), 잎맥을 따라 접힌 각, 카드에서 잎이 덮는 몫
		void LeafCardShape(float& aspect, float& fold, float& coverage) const
		{
			aspect = 0.62f; fold = 0.24f; coverage = 0.55f;   // 참나무
			switch (P.LeafStyle)
			{
			case TreeParams::ProcLeaf::Beech: aspect = 0.6f; fold = 0.14f; coverage = 0.6f; break;
			case TreeParams::ProcLeaf::Birch: aspect = 0.78f; fold = 0.1f; coverage = 0.6f; break;
			case TreeParams::ProcLeaf::Maple: aspect = 1.0f; fold = 0.08f; coverage = 0.5f; break;
			case TreeParams::ProcLeaf::Elliptic: aspect = 0.5f; fold = 0.12f; coverage = 0.65f; break;
			case TreeParams::ProcLeaf::Hazel: aspect = 0.85f; fold = 0.12f; coverage = 0.65f; break;
			default: break;
			}
		}

		// 잎 배치: 정했으면 그대로, Auto 면 꼴의 기본
		TreeParams::LeafArrangement ArrangementOf() const
		{
			using A = TreeParams::LeafArrangement;
			if (P.Arrangement != A::Auto)
				return P.Arrangement;
			switch (P.LeafStyle)
			{
			case TreeParams::ProcLeaf::Beech:
			case TreeParams::ProcLeaf::Hazel: return A::TwoRanked;
			case TreeParams::ProcLeaf::Birch: return A::Spiral;
			case TreeParams::ProcLeaf::Maple:
			case TreeParams::ProcLeaf::Elliptic: return A::Opposite;
			default: return A::Rosette;
			}
		}

		// 잔가지 위 자리 t (0 밑동 → 1 끝): 점 · 방향 · 반지름 · 마디
		void TwigAt(const std::vector<Node>& nodes, int segs, float t, XMVECTOR& p, XMVECTOR& d, float& r, int& i0) const
		{
			const float fi = std::clamp(t, 0.0f, 1.0f) * segs;
			i0 = (std::min)((int)fi, segs - 1);
			const float fr = fi - i0;
			p = XMVectorLerp(XMLoadFloat3(&nodes[i0].Pos), XMLoadFloat3(&nodes[i0 + 1].Pos), fr);
			d = XMVector3Normalize(XMVectorLerp(XMLoadFloat3(&nodes[i0].Dir), XMLoadFloat3(&nodes[i0 + 1].Dir), fr));
			r = nodes[i0].Radius + (nodes[i0 + 1].Radius - nodes[i0].Radius) * fr;
		}

		// 잎면이 보는 쪽: ref 를 잎 방향에 수직으로 내리고 잎 방향 둘레로 roll 만큼 비튼다
		static XMVECTOR LeafFace(FXMVECTOR ref, FXMVECTOR leafDir, float roll)
		{
			XMVECTOR face = XMVectorSubtract(ref, XMVectorScale(leafDir, XMVectorGetX(XMVector3Dot(ref, leafDir))));
			face = XMVectorGetX(XMVector3LengthSq(face)) < 1e-6f ? Perpendicular(leafDir) : XMVector3Normalize(face);
			return XMVector3Normalize(XMVectorAdd(XMVectorScale(face, cosf(roll)), XMVectorScale(XMVector3Cross(leafDir, face), sinf(roll))));
		}

		// LOD1: 세 장 중 한 장만, 대신 크게 (난수는 모두 쓴 뒤에 건너뛴다 — LOD0 과 모양이 같다)
		bool KeepLod(int c, float& size) const
		{
			if (Lod == 0)
				return true;
			if (c % 3 != 0)
				return false;
			size *= 1.55f;
			return true;
		}

		// 너도밤 · 자작: 잔가지를 따라 고르게 어긋나기. 너도밤은 두 줄 (180° — 잎이 수평면에 펼쳐진 납작한 잎 가지), 자작은 2/5 나선 (144°) 에 조금 늘어진다
		void AddLeavesAlternate(const std::vector<Node>& nodes, int segs, const BoneSpan& span, const WindInfo& wi)
		{
			const bool beech = ArrangementOf() == TreeParams::LeafArrangement::TwoRanked;   // 두 줄 (수평으로 펼친 잎 가지) — 아니면 나선 · 조금 늘어짐
			float aspect, fold, coverage;
			LeafCardShape(aspect, fold, coverage);
			const int count = P.LeafCards;
			const XMVECTOR crownCenter = XMVectorSet(0.0f, P.Height * 0.62f, 0.0f, 0.0f);
			const XMVECTOR up = XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);
			for (int c = 0; c < count && M.LeafCardCount < kMaxLeafCardsSkeletal; ++c)
			{
				const float t = std::clamp(P.LeafStart + (1.0f - P.LeafStart) * (c + 0.6f + LR.S() * 0.2f) / count, 0.0f, 1.0f);
				XMVECTOR p, d;
				float r;
				int i0;
				TwigAt(nodes, segs, t, p, d, r, i0);
				XMVECTOR n0 = XMVector3Cross(d, up);
				n0 = beech && XMVectorGetX(XMVector3LengthSq(n0)) > 0.05f ? XMVector3Normalize(n0) : Perpendicular(d);
				const float az = beech ? ((c & 1) ? XM_PI : 0.0f) + LR.S() * 0.3f : c * 2.5132741f + LR.S() * 0.3f;
				const XMVECTOR side = XMVectorAdd(XMVectorScale(n0, cosf(az)), XMVectorScale(XMVector3Cross(d, n0), sinf(az)));
				const float tilt = (beech ? 1.05f : 0.8f) + LR.S() * 0.22f;
				const XMVECTOR leafDir = XMVector3Normalize(XMVectorAdd(XMVectorAdd(XMVectorScale(d, cosf(tilt)), XMVectorScale(side, sinf(tilt))),
					XMVectorSet(0.0f, beech ? 0.05f : -0.18f, 0.0f, 0.0f)));
				const XMVECTOR outward = XMVector3Normalize(XMVectorAdd(XMVectorSubtract(p, crownCenter), XMVectorSet(0, 0.01f, 0, 0)));
				const XMVECTOR ref = beech ? XMVector3Normalize(XMVectorAdd(XMVectorScale(up, 0.8f), XMVectorScale(outward, 0.35f)))
					: XMVector3Normalize(XMVectorAdd(XMVectorAdd(XMVectorScale(outward, 0.7f), XMVectorScale(up, 0.5f)), XMVectorScale(side, 0.2f)));
				const XMVECTOR face = LeafFace(ref, leafDir, LR.S() * 0.4f);
				float size = P.LeafCardSize * (0.8f + 0.4f * LR.U()) * (beech ? 0.8f + 0.3f * t : 1.0f);
				const float seed = LR.U();
				const float droop = beech ? 0.05f + 0.15f * LR.U() : 0.1f + 0.2f * LR.U();
				if (!KeepLod(c, size))
					continue;
				EmitLeafSkeletal(XMVectorAdd(p, XMVectorScale(side, r)), leafDir, face, size, seed, droop, span.Of(i0), wi, aspect, fold, coverage, 1.0f);
			}
		}

		// 단풍: 마주나기 (짝마다 90° 돌아 — 십자 마주나기), 잎자루가 길어 잎이 순에서 멀리 펼쳐진다 (카드 = 정사각, 잎자루 포함)
		void AddLeavesOpposite(const std::vector<Node>& nodes, int segs, const BoneSpan& span, const WindInfo& wi)
		{
			const int pairs = (std::max)(1, (P.LeafCards + 1) / 2);
			const XMVECTOR crownCenter = XMVectorSet(0.0f, P.Height * 0.62f, 0.0f, 0.0f);
			const XMVECTOR up = XMVectorSet(0.0f, 1.0f, 0.0f, 0.0f);
			int c = 0;
			for (int k = 0; k < pairs && M.LeafCardCount < kMaxLeafCardsSkeletal; ++k)
			{
				const float t = std::clamp(P.LeafStart + (1.0f - P.LeafStart) * (k + 0.7f) / pairs, 0.0f, 1.0f);
				XMVECTOR p, d;
				float r;
				int i0;
				TwigAt(nodes, segs, t, p, d, r, i0);
				const XMVECTOR n0 = Perpendicular(d);
				const float az0 = k * XM_PIDIV2 + LR.S() * 0.15f;
				for (int j = 0; j < 2; ++j, ++c)
				{
					const float az = az0 + j * XM_PI;
					const XMVECTOR side = XMVectorAdd(XMVectorScale(n0, cosf(az)), XMVectorScale(XMVector3Cross(d, n0), sinf(az)));
					const float tilt = 1.1f + LR.S() * 0.2f;
					const XMVECTOR leafDir = XMVector3Normalize(XMVectorAdd(XMVectorScale(d, cosf(tilt)), XMVectorScale(side, sinf(tilt))));
					const XMVECTOR outward = XMVector3Normalize(XMVectorAdd(XMVectorSubtract(p, crownCenter), XMVectorSet(0, 0.01f, 0, 0)));
					const XMVECTOR ref = XMVector3Normalize(XMVectorAdd(XMVectorScale(outward, 0.6f), XMVectorScale(up, 0.6f)));
					const XMVECTOR face = LeafFace(ref, leafDir, LR.S() * 0.35f);
					float size = P.LeafCardSize * (0.75f + 0.45f * LR.U());
					const float seed = LR.U();
					const float droop = 0.12f + 0.18f * LR.U();
					if (!KeepLod(c, size))
						continue;
					float aspect, fold, coverage;
					LeafCardShape(aspect, fold, coverage);
					EmitLeafSkeletal(XMVectorAdd(p, XMVectorScale(side, r)), leafDir, face, size, seed, droop, span.Of(i0), wi, aspect, fold, coverage, 1.0f);
				}
			}
		}

		// 소나무: 잔가지의 LeafStart 부터 끝까지 바늘잎 다발 — 다발마다 부채꼴 카드 둘을 십자로 (어느 쪽에서 봐도 솔).
		//  바늘잎은 앞 · 바깥으로 25° 쯤, 조금 위로. 바늘잎은 단단해 잎 떨림이 작다
		void AddNeedleTufts(const std::vector<Node>& nodes, int segs, const BoneSpan& span, const WindInfo& wi, float startAt = -1.0f, int countAt = -1)
		{
			const int count = countAt > 0 ? countAt : P.LeafCards;
			const float start = startAt >= 0.0f ? startAt : P.LeafStart;
			int c = 0;
			for (int k = 0; k < count && M.LeafCardCount < kMaxLeafCardsSkeletal; ++k)
			{
				const float t = std::clamp(start + (1.0f - start) * (k + 0.5f) / count, 0.0f, 1.0f);
				XMVECTOR p, d;
				float r;
				int i0;
				TwigAt(nodes, segs, t, p, d, r, i0);
				const XMVECTOR n0 = Perpendicular(d);
				const float az = k * 2.39996f + LR.S() * 0.3f;
				const XMVECTOR side = XMVectorAdd(XMVectorScale(n0, cosf(az)), XMVectorScale(XMVector3Cross(d, n0), sinf(az)));
				const float tilt = 0.7f + LR.S() * 0.15f;   // 다발 가운데가 잔가지에서 40° — 부채 (±35°) 가 5 ~ 75° 로 펼쳐진다
				const XMVECTOR leafDir = XMVector3Normalize(XMVectorAdd(XMVectorAdd(XMVectorScale(d, cosf(tilt)), XMVectorScale(side, sinf(tilt))), XMVectorSet(0, 0.1f, 0, 0)));
				const XMVECTOR faceA = LeafFace(side, leafDir, 0.0f);
				const XMVECTOR faceB = XMVector3Normalize(XMVector3Cross(leafDir, faceA));
				float size = P.LeafCardSize * (0.85f + 0.3f * LR.U());
				const float seedA = LR.U(), seedB = LR.U();
				for (int j = 0; j < 2; ++j, ++c)
				{
					float sz = size;
					if (!KeepLod(c, sz))
						continue;
					EmitLeafSkeletal(p, leafDir, j == 0 ? faceA : faceB, sz, j == 0 ? seedA : seedB, 0.0f, span.Of(i0), wi, 0.9f, 0.0f, 0.3f, 0.25f);
				}
			}
		}

		// 가문비: 짧은 바늘잎이 잔가지 둘레를 빙 둘러 (병 솔) — 잔가지를 따라 빗 카드 (가운데 = 잔가지, 양쪽에 앞으로 비스듬한 바늘잎) 둘을
		//  십자로, 카드 길이의 75 % 마다. 잔가지 길이로 수를 정한다 (LeafCards 가 상한)
		void AddNeedleCombs(const std::vector<Node>& nodes, int segs, const BoneSpan& span, const WindInfo& wi, float startAt = -1.0f, int maxCount = -1)
		{
			const float twigLen = nodes[segs].Dist;
			const float size = P.LeafCardSize;
			const float from = startAt >= 0.0f ? startAt : P.LeafStart;
			const int n = std::clamp((int)lroundf((1.0f - from) * twigLen / (size * 0.75f)), 1, (std::max)(1, maxCount > 0 ? maxCount : P.LeafCards));
			int c = 0;
			for (int k = 0; k < n && M.LeafCardCount < kMaxLeafCardsSkeletal; ++k)
			{
				const float t = std::clamp(from + (1.0f - from) * (float)k / n, 0.0f, 1.0f);
				XMVECTOR p, d;
				float r;
				int i0;
				TwigAt(nodes, segs, t, p, d, r, i0);
				const XMVECTOR n0 = Perpendicular(d);
				const float az = k * 0.6f + LR.S() * 0.2f;
				const XMVECTOR faceA = XMVectorAdd(XMVectorScale(n0, cosf(az)), XMVectorScale(XMVector3Cross(d, n0), sinf(az)));
				const XMVECTOR faceB = XMVector3Normalize(XMVector3Cross(d, faceA));
				const float seedA = LR.U(), seedB = LR.U();
				for (int j = 0; j < 2; ++j, ++c)
				{
					float sz = size * (0.9f + 0.1f * (j == 0 ? seedA : seedB));
					if (!KeepLod(c, sz))
						continue;
					EmitLeafSkeletal(p, d, j == 0 ? faceA : faceB, sz, j == 0 ? seedA : seedB, 0.0f, span.Of(i0), wi, 0.42f, 0.0f, 0.35f, 0.15f);
				}
			}
		}

		// aspect = 카드 폭 / 길이 (잎 꼴에 맞춰 빈 곳을 줄인다 — 참나무 0.62), fold = 잎맥을 따라 접힌 각 (라디안), coverage = 카드에서 잎이 덮는 몫 (바람 넓이 · 수관 빛),
		//  flutter = 잎 떨림 배율 (바늘잎은 단단하다)
		void EmitLeafSkeletal(FXMVECTOR p, FXMVECTOR dir, FXMVECTOR face, float size, float seed, float droop, int bone, const WindInfo& wi,
			float kAspect = 0.62f, float kFold = 0.24f, float coverage = 0.55f, float flutter = 1.0f)
		{
			constexpr int kRows = 2;
			const float halfW = size * kAspect * 0.5f;
			const XMVECTOR right0 = XMVector3Normalize(XMVector3Cross(dir, face));
			const uint32_t base = (uint32_t)LeafV.size();
			XMVECTOR spine = p;
			XMVECTOR center = XMVectorZero();
			XMVECTOR rowNormal[kRows];
			for (int j = 0; j < kRows; ++j)
			{
				const float v = (float)j / (kRows - 1);
				const float th = droop * v;
				if (j > 0)
				{
					const float thm = droop * 0.5f;
					spine = XMVectorAdd(spine, XMVectorScale(XMVector3Normalize(XMVectorSubtract(XMVectorScale(dir, cosf(thm)), XMVectorScale(face, sinf(thm)))), size));
				}
				const XMVECTOR t = XMVector3Normalize(XMVectorSubtract(XMVectorScale(dir, cosf(th)), XMVectorScale(face, sinf(th))));
				const XMVECTOR nj = XMVector3Normalize(XMVectorAdd(XMVectorScale(face, cosf(th)), XMVectorScale(dir, sinf(th))));
				rowNormal[j] = nj;
				center = XMVectorAdd(center, spine);
				for (int k = 0; k < 3; ++k)
				{
					const float sd = (float)(k - 1);   // -1 왼쪽, 0 잎맥, 1 오른쪽
					const XMVECTOR pos = XMVectorAdd(XMVectorAdd(spine, XMVectorScale(right0, sd * halfW * cosf(kFold))), XMVectorScale(nj, fabsf(sd) * halfW * sinf(kFold)));
					const XMVECTOR nn = XMVector3Normalize(XMVectorSubtract(XMVectorScale(nj, cosf(kFold)), XMVectorScale(right0, sd * sinf(kFold))));
					TreeVertex vx = {};
					vx.Pos = F3(pos);
					vx.Normal = F3(nn);
					vx.UV = XMFLOAT2(k * 0.5f, v);
					vx.Wind = XMFLOAT4((float)bone, (float)bone, 1.0f, v * size * flutter);
					vx.Axis = XMFLOAT4(XMVectorGetX(t), XMVectorGetY(t), XMVectorGetZ(t), 1.0f);
					vx.Phase = XMFLOAT4(wi.Phase1, wi.Phase2, seed, 0.0f);
					LeafV.push_back(vx);
					LeafNormals.push_back(F3(nn));
				}
			}
			for (int j = 0; j + 1 < kRows; ++j)
				for (int k = 0; k < 2; ++k)
				{
					const uint32_t a = base + j * 3 + k, b = a + 1, c = a + 3, d = c + 1;
					AddTri(LeafI, LeafV, a, c, b, rowNormal[j]);
					AddTri(LeafI, LeafV, b, c, d, rowNormal[j]);
				}
			M.LeafCardCount++;
			// 바람 넓이 · 수관 빛 (잎이 카드의 coverage 만큼)
			const float area = size * size * kAspect * coverage;
			if ((int)BoneLeafArea.size() <= bone)
			{
				BoneLeafArea.resize(bone + 1, 0.0f);
				BoneLeafCenter.resize(bone + 1, XMFLOAT3(0, 0, 0));
			}
			BoneLeafArea[bone] += area;
			const XMVECTOR c = XMVectorAdd(XMLoadFloat3(&BoneLeafCenter[bone]), XMVectorScale(center, area / (float)kRows));
			BoneLeafCenter[bone] = F3(c);
			const XMFLOAT3 mid = F3(XMVectorScale(center, 1.0f / (float)kRows));
			LeafSplat.push_back(XMFLOAT4(mid.x, mid.y, mid.z, area));
		}

		// 본마다 매달린 것 전부 (자기 + 아래 본 + 잎): 질량 · 바람 넓이 · 질량 중심 · 압력 중심, 그리고 체인 (가지) 의 고유 진동수 · 휘는 한계.
		//  Unreal Dynamic Wind 처럼 본마다 아래에 매단 것의 합을 가진다 — 줄기는 수관 전체의 무게 · 바람을 받는다
		void FinishBones()
		{
			std::vector<TreeBone>& bones = M.Bones;
			const size_t n = bones.size();
			if (n == 0)
				return;
			BoneLeafArea.resize(n, 0.0f);
			BoneLeafCenter.resize(n, XMFLOAT3(0, 0, 0));
			std::vector<float> mass(n), drag(n), wood(n);
			std::vector<XMVECTOR> comSum(n), copSum(n);
			constexpr float kWoodDensity = 700.0f;   // kg/m³ (Unreal Dynamic Wind 의 Density 기본과 같다)
			constexpr float kLeafAreal = 0.25f;      // kg/m² (잎 + 잎자루)
			constexpr float kLeafShelter = 0.55f;    // 잎끼리 가려 바람을 덜 받는 몫
			for (size_t i = 0; i < n; ++i)
			{
				const TreeBone& b = bones[i];
				const float r = b.Radius * 0.85f;   // 마디 안에서 가늘어지는 몫
				wood[i] = kWoodDensity * XM_PI * r * r * b.Length;
				const XMVECTOR mid = XMVectorAdd(XMLoadFloat3(&b.Joint), XMVectorScale(XMLoadFloat3(&b.Dir), b.Length * 0.5f));
				const float woodDrag = 2.0f * r * b.Length * 0.8f;
				const float leafArea = BoneLeafArea[i];
				const XMVECTOR leafC = leafArea > 0.0f ? XMVectorScale(XMLoadFloat3(&BoneLeafCenter[i]), 1.0f / leafArea) : mid;
				mass[i] = wood[i] + leafArea * kLeafAreal;
				drag[i] = woodDrag + leafArea * kLeafShelter;
				comSum[i] = XMVectorAdd(XMVectorScale(mid, wood[i]), XMVectorScale(leafC, leafArea * kLeafAreal));
				copSum[i] = XMVectorAdd(XMVectorScale(mid, woodDrag), XMVectorScale(leafC, leafArea * kLeafShelter));
			}
			for (size_t i = n; i-- > 1;)   // 부모 번호 < 자기 번호: 뒤에서 앞으로 더하면 부모가 아래 전부를 받는다
			{
				const int p = bones[i].Parent;
				if (p < 0)
					continue;
				mass[p] += mass[i];
				drag[p] += drag[i];
				comSum[p] = XMVectorAdd(comSum[p], comSum[i]);
				copSum[p] = XMVectorAdd(copSum[p], copSum[i]);
			}
			for (size_t i = 0; i < n; ++i)
			{
				TreeBone& b = bones[i];
				b.Mass = mass[i];
				b.DragArea = drag[i];
				b.CenterOfMass = F3(XMVectorScale(comSum[i], 1.0f / (std::max)(mass[i], 1e-6f)));
				b.CenterOfPressure = F3(XMVectorScale(copSum[i], 1.0f / (std::max)(drag[i], 1e-6f)));
			}
			// 체인 (가지 하나) 의 고유 진동수: 외팔보 f ∝ r / L² × √(나무 질량 / 매단 전체 질량) — 잎 · 잔가지가 무거울수록 느리다.
			//  상수 205 는 큰 참나무 줄기 ~0.5 Hz · 1 차 가지 ~1 Hz · 잔가지 2 ~ 4 Hz 가 나오게 맞춘 값. 끝 마디일수록 조금 빠르다
			static const float kFreqMin[4] = { 0.25f, 0.5f, 0.8f, 1.2f }, kFreqMax[4] = { 1.2f, 2.5f, 4.0f, 6.0f };
			static const float kChainBend[4] = { 0.12f, 0.5f, 0.8f, 1.0f };   // 체인 전체가 휘는 한계 (라디안, 밑동 → 끝)
			for (const Chain& c : Chains)
			{
				float chainWood = 0.0f;
				for (int k = 0; k < c.Count; ++k)
					chainWood += wood[c.First + k];
				const int lv = std::clamp(c.Level, 0, 3);
				const float total = (std::max)(bones[c.First].Mass, 1e-6f);
				const float f = std::clamp(205.0f * c.Radius / (std::max)(c.Length * c.Length, 1e-4f) * sqrtf(std::clamp(chainWood / total, 0.0f, 1.0f)),
					kFreqMin[lv], kFreqMax[lv]);
				for (int k = 0; k < c.Count; ++k)
				{
					TreeBone& b = bones[c.First + k];
					b.Frequency = f * (1.0f + 0.25f * k / (float)(std::max)(1, c.Count - 1));
					b.MaxBend = kChainBend[lv] * b.Length / (std::max)(c.Length, 1e-3f);
				}
			}
		}

		// 꽃이 있는 종: 잎 카드는 아틀라스 칸 0 ~ 2, 꽃 카드는 칸 3 (꽃잎 무늬). 난수 하나로 칸 · 칸 안 값을 정한다 (난수 순서가 그대로)
		float LeafSeed(float r) const
		{
			if (P.FlowerPetals <= 0)
				return r;
			const float s3 = r * 3.0f;
			const float k = floorf(s3);
			return (k + 0.04f + 0.92f * (s3 - k)) * 0.25f;
		}
		static float FlowerSeed(float r) { return (3.0f + 0.04f + 0.92f * r) * 0.25f; }

		// 카드 한 장. p = 카드 아래 가운데 (v = 0), up = 카드 위쪽, n = 면 법선 (right = up × n).
		//  segments == 1: 잎이 덮인 곳을 감싸는 다각형 (투명한 귀퉁이를 덜 칠한다 — 셰이더 TreeLeafSample 과 같은 시드 → 칸 · 뒤집기)
		//  segments > 1: 길이 방향 띠, 끝으로 갈수록 droop 만큼 아래로 휜다 (면에 수직으로 — 풀잎 · 고사리 · 야자 잎)
		void EmitCard(FXMVECTOR p, FXMVECTOR up, FXMVECTOR n, float size, float seed, int segments, float droop, float w1, float w2, const WindInfo& wi)
		{
			const XMVECTOR right = XMVector3Normalize(XMVector3Cross(up, n));
			if (segments <= 1)
			{
				XMFLOAT2 uvs[8] = { { 0, 0 }, { 1, 0 }, { 1, 1 }, { 0, 1 } };
				int count = 4;
				if (P.LeafLengthForHull >= 0.0f)
				{
					const float cellF = (seed - floorf(seed)) * 4.0f;
					const float flipF = seed * 7.31f - floorf(seed * 7.31f);
					const bool nearEdge = fabsf(cellF - roundf(cellF)) < 1e-3f || fabsf(flipF - 0.5f) < 1e-3f;   // 셰이더와 반올림이 갈릴 수 있으면 사각형
					if (!nearEdge)
					{
						const TreeTextures::LeafHull& hull = TreeTextures::LeafCardHull((int)P.Leaf, P.LeavesPerCard, P.LeafLengthForHull, (int)floorf(cellF), P.FlowerPetals);
						const bool flip = flipF > 0.5f;
						count = hull.Count;
						for (int k = 0; k < count; ++k)
							uvs[k] = { flip ? 1.0f - hull.Points[k].x : hull.Points[k].x, hull.Points[k].y };
					}
				}
				const uint32_t base = (uint32_t)LeafV.size();
				for (int k = 0; k < count; ++k)
				{
					TreeVertex v = {};
					v.Pos = F3(XMVectorAdd(XMVectorAdd(p, XMVectorScale(right, (uvs[k].x - 0.5f) * size)), XMVectorScale(up, uvs[k].y * size)));
					v.Normal = F3(n);
					v.UV = uvs[k];
					v.Wind = XMFLOAT4(0.0f, w1, w2, uvs[k].y * size);
					v.Axis = XMFLOAT4(XMVectorGetX(up), XMVectorGetY(up), XMVectorGetZ(up), 1.0f);
					v.Phase = XMFLOAT4(wi.Phase1, wi.Phase2, seed, 0.0f);
					LeafV.push_back(v);
					LeafNormals.push_back(F3(n));
				}
				for (int k = 1; k + 1 < count; ++k)   // 볼록 다각형 = 부채꼴 삼각형
					AddTri(LeafI, LeafV, base, base + k, base + k + 1, n);
				M.LeafCardCount++;
				return;
			}
			// 휘는 띠: 마디 i 의 방향 = up 을 (right 축으로) droop · v 만큼 돌린 것. 아래로 휘는 쪽 = 법선 반대 / 같은 쪽 중 y 가 줄어드는 쪽
			const float sgn = XMVectorGetY(n) > 0.0f ? -1.0f : 1.0f;
			const uint32_t base = (uint32_t)LeafV.size();
			XMVECTOR pos = p;
			for (int i = 0; i <= segments; ++i)
			{
				const float v = (float)i / segments;
				const float th = droop * v;
				const XMVECTOR d = XMVectorAdd(XMVectorScale(up, cosf(th)), XMVectorScale(n, sgn * sinf(th)));
				const XMVECTOR nn = XMVectorSubtract(XMVectorScale(n, cosf(th)), XMVectorScale(up, sgn * sinf(th)));
				for (int k = 0; k < 2; ++k)
				{
					TreeVertex vx = {};
					vx.Pos = F3(XMVectorAdd(pos, XMVectorScale(right, (k - 0.5f) * size)));
					vx.Normal = F3(nn);
					vx.UV = XMFLOAT2((float)k, v);
					vx.Wind = XMFLOAT4(0.0f, w1, w2, v * size);
					vx.Axis = XMFLOAT4(XMVectorGetX(d), XMVectorGetY(d), XMVectorGetZ(d), 1.0f);
					vx.Phase = XMFLOAT4(wi.Phase1, wi.Phase2, seed, 0.0f);
					LeafV.push_back(vx);
					LeafNormals.push_back(F3(nn));
				}
				if (i < segments)
				{
					// 다음 마디까지: 마디 가운데 방향으로 한 칸
					const float thm = droop * (v + 0.5f / segments);
					const XMVECTOR dm = XMVectorAdd(XMVectorScale(up, cosf(thm)), XMVectorScale(n, sgn * sinf(thm)));
					pos = XMVectorAdd(pos, XMVectorScale(dm, size / segments));
				}
			}
			for (int i = 0; i < segments; ++i)
			{
				const uint32_t a = base + i * 2, b = a + 1, c = a + 2, d = a + 3;
				const XMVECTOR ref = XMLoadFloat3(&LeafNormals[a]);
				AddTri(LeafI, LeafV, a, b, d, ref);
				AddTri(LeafI, LeafV, a, d, c, ref);
			}
			M.LeafCardCount++;
		}

		void AddLeaves(const std::vector<Node>& nodes, int segs, int level, float length, const WindInfo& wi)
		{
			const bool needle = P.Leaf == TreeParams::LeafShape::Needle;
			for (int c = 0; c < P.LeafCards && M.LeafCardCount < kMaxLeafCards; ++c)
			{
				const float tl = std::clamp(P.LeafStart + (1.0f - P.LeafStart) * (c + 0.5f + R.S() * 0.4f) / (float)P.LeafCards, 0.0f, 1.0f);
				const float fi = tl * segs;
				const int i0 = (std::min)((int)fi, segs - 1);
				const float fr = fi - i0;
				const XMVECTOR p = XMVectorLerp(XMLoadFloat3(&nodes[i0].Pos), XMLoadFloat3(&nodes[i0 + 1].Pos), fr);
				const XMVECTOR d = XMVector3Normalize(XMVectorLerp(XMLoadFloat3(&nodes[i0].Dir), XMLoadFloat3(&nodes[i0 + 1].Dir), fr));

				// 카드 위쪽: 가지 방향에서 바깥으로 기울임 (끝 카드는 가지 방향 그대로)
				const float az = R.U() * XM_2PI;
				const XMVECTOR n0 = Perpendicular(d);
				const XMVECTOR side = XMVectorAdd(XMVectorScale(n0, cosf(az)), XMVectorScale(XMVector3Cross(d, n0), sinf(az)));
				const float tilt = (c == P.LeafCards - 1) ? 0.15f : (needle ? 0.55f : 0.95f) + R.S() * 0.25f;
				const XMVECTOR up = XMVector3Normalize(XMVectorAdd(XMVectorAdd(XMVectorScale(d, cosf(tilt)), XMVectorScale(side, sinf(tilt))), XMVectorSet(0, 0.25f, 0, 0)));
				// 카드 면: 대략 위/바깥을 보게 + 무작위 비틀기
				XMVECTOR ref = XMVector3Normalize(XMVectorAdd(side, XMVectorSet(0, 0.7f, 0, 0)));
				XMVECTOR n = XMVectorSubtract(ref, XMVectorScale(up, XMVectorGetX(XMVector3Dot(ref, up))));
				if (XMVectorGetX(XMVector3LengthSq(n)) < 1e-6f)
					n = Perpendicular(up);
				n = XMVector3Normalize(n);
				const float roll = R.S() * 0.8f;
				n = XMVector3Normalize(XMVectorAdd(XMVectorScale(n, cosf(roll)), XMVectorScale(XMVector3Cross(up, n), sinf(roll))));

				float size = P.LeafCardSize * (0.8f + 0.4f * R.U());
				const float seed = LeafSeed(R.U());
				// LOD1: 카드 두 장 중 한 장만, 대신 크게 (난수는 모두 쓴 뒤에 건너뛴다)
				if (Lod > 0)
				{
					if (c & 1)
						continue;
					size *= 1.45f;
				}
				float w1, w2;
				Winds(level, tl, length, wi, w1, w2);
				EmitCard(p, up, n, size, seed, P.CardSegments, P.Droop, w1, w2, wi);
			}
			// 꽃: 마지막 단계 가지의 끝쪽 (잎 다음 난수 — 꽃 없는 종은 모양이 그대로)
			for (int c = 0; c < P.FlowerCards && P.FlowerPetals > 0 && M.LeafCardCount < kMaxLeafCards; ++c)
			{
				const float tl = 0.55f + 0.45f * R.U();
				const float fi = tl * segs;
				const int i0 = (std::min)((int)fi, segs - 1);
				const float fr = fi - i0;
				const XMVECTOR p = XMVectorLerp(XMLoadFloat3(&nodes[i0].Pos), XMLoadFloat3(&nodes[i0 + 1].Pos), fr);
				const XMVECTOR d = XMVector3Normalize(XMVectorLerp(XMLoadFloat3(&nodes[i0].Dir), XMLoadFloat3(&nodes[i0 + 1].Dir), fr));
				const float az = R.U() * XM_2PI;
				const XMVECTOR n0 = Perpendicular(d);
				const XMVECTOR side = XMVectorAdd(XMVectorScale(n0, cosf(az)), XMVectorScale(XMVector3Cross(d, n0), sinf(az)));
				const float size = P.FlowerSize * (0.8f + 0.4f * R.U());
				const float seed = FlowerSeed(R.U());
				if (Lod > 0 && (c & 1))
					continue;
				float w1, w2;
				Winds(level, tl, length, wi, w1, w2);
				AddFlower(XMVectorAdd(p, XMVectorScale(side, size * 0.2f)), XMVector3Normalize(XMVectorAdd(side, XMVectorSet(0, 0.8f, 0, 0))), size, seed, w1, w2, wi);
			}
		}

		// 꽃 한 송이: 가운데 = at, 꽃이 보는 쪽 = face (카드 면 법선)
		void AddFlower(FXMVECTOR at, FXMVECTOR face, float size, float seed, float w1, float w2, const WindInfo& wi)
		{
			const XMVECTOR n = XMVector3Normalize(face);
			XMVECTOR up = Perpendicular(n);
			const XMVECTOR p = XMVectorSubtract(at, XMVectorScale(up, size * 0.5f));
			EmitCard(p, up, n, size, seed, 1, 0.0f, w1, w2, wi);
		}

		// 밑동에서 잎 카드 (Grass · Fern · Rosette · Flower 잎): 황금각으로 돌며, 세로에서 CardSpread 쯤 벌어진다
		void AddBaseCards()
		{
			WindInfo wi;
			for (int c = 0; c < P.LeafCards && M.LeafCardCount < kMaxLeafCards; ++c)
			{
				const float az = c * 2.39996f + R.S() * 0.35f;
				const float el = XMConvertToRadians(P.CardSpread * (0.55f + 0.6f * R.U()));
				const XMVECTOR radial = XMVectorSet(cosf(az), 0.0f, sinf(az), 0.0f);
				const XMVECTOR tangent = XMVectorSet(-sinf(az), 0.0f, cosf(az), 0.0f);
				const XMVECTOR up = XMVector3Normalize(XMVectorAdd(XMVectorScale(radial, sinf(el)), XMVectorSet(0.0f, cosf(el), 0.0f, 0.0f)));
				XMVECTOR n = XMVector3Normalize(XMVector3Cross(up, tangent));
				if (XMVectorGetY(n) < 0.0f)
					n = XMVectorNegate(n);
				float size = P.LeafCardSize * (0.75f + 0.45f * R.U());
				const XMVECTOR base = XMVectorAdd(XMVectorScale(radial, R.U() * 0.06f * size), XMVectorSet(0.0f, -0.01f * size, 0.0f, 0.0f));
				const float seed = LeafSeed(R.U());
				const float droop = P.Droop * (0.7f + 0.6f * R.U());
				wi.Phase1 = R.U();
				wi.Phase2 = R.U();
				if (Lod > 0)
				{
					if (c & 1)
						continue;
					size *= 1.3f;
				}
				EmitCard(base, up, n, size, seed, P.CardSegments, droop, 0.0f, 0.0f, wi);
			}
		}

		// 꽃대 (Flower): 가는 관 + 끝 (이삭이면 위쪽 여러 송이)
		void AddStems()
		{
			for (int s = 0; s < P.Stems; ++s)
			{
				const float az = s * 2.39996f + R.S() * 0.5f;
				const float tilt = XMConvertToRadians(P.CardSpread * 0.35f * R.U());
				const float len = P.Height * (0.75f + 0.3f * R.U());
				const float bend = R.S() * 0.25f;
				WindInfo wi;
				wi.Phase1 = R.U();
				wi.Phase2 = R.U();
				const XMVECTOR radial = XMVectorSet(cosf(az), 0.0f, sinf(az), 0.0f);
				XMVECTOR dir = XMVector3Normalize(XMVectorAdd(XMVectorScale(radial, sinf(tilt)), XMVectorSet(0.0f, cosf(tilt), 0.0f, 0.0f)));
				constexpr int kSegs = 4;
				std::vector<Node> nodes(kSegs + 1);
				XMVECTOR pos = XMVectorScale(radial, 0.02f * P.Height);
				const float r0 = (std::max)(P.Radius, 0.002f);
				for (int i = 0; i <= kSegs; ++i)
				{
					const float t = (float)i / kSegs;
					nodes[i] = { F3(pos), F3(dir), r0 * (1.0f - 0.5f * t), t * len };
					pos = XMVectorAdd(pos, XMVectorScale(dir, len / kSegs));
					dir = XMVector3Normalize(XMVectorAdd(dir, XMVectorScale(radial, bend / kSegs)));
				}
				// 관 (4 변, 가지 1 단계처럼 흔들린다)
				if (Lod == 0 || s % 2 == 0)
				{
					const int sides = Lod == 0 ? 4 : 3;
					const uint32_t base = (uint32_t)M.Vertices.size();
					XMVECTOR n = Perpendicular(XMLoadFloat3(&nodes[0].Dir));
					for (int i = 0; i <= kSegs; ++i)
					{
						const XMVECTOR di = XMLoadFloat3(&nodes[i].Dir);
						n = XMVector3Normalize(XMVectorSubtract(n, XMVectorScale(di, XMVectorGetX(XMVector3Dot(n, di)))));
						const XMVECTOR b = XMVector3Cross(di, n);
						const float t = (float)i / kSegs;
						for (int k = 0; k <= sides; ++k)
						{
							const float a = XM_2PI * k / sides;
							const XMVECTOR off = XMVectorAdd(XMVectorScale(n, cosf(a)), XMVectorScale(b, sinf(a)));
							TreeVertex v = {};
							v.Pos = F3(XMVectorAdd(XMLoadFloat3(&nodes[i].Pos), XMVectorScale(off, nodes[i].Radius)));
							v.Normal = F3(off);
							v.UV = XMFLOAT2((float)k / sides, nodes[i].Dist);
							v.Wind = XMFLOAT4(0.0f, Weight1(t, len), 0.0f, 0.0f);
							v.Axis = XMFLOAT4(nodes[i].Dir.x, nodes[i].Dir.y, nodes[i].Dir.z, 0.9f);
							v.Phase = XMFLOAT4(wi.Phase1, wi.Phase2, 0.0f, r0);
							M.Vertices.push_back(v);
						}
					}
					for (int i = 0; i < kSegs; ++i)
						for (int k = 0; k < sides; ++k)
						{
							const uint32_t a = base + i * (sides + 1) + k, bb = a + 1, c = a + (sides + 1), dd = c + 1;
							const XMVECTOR ref = XMLoadFloat3(&M.Vertices[a].Normal);
							AddTri(M.Indices, M.Vertices, a, c, bb, ref);
							AddTri(M.Indices, M.Vertices, bb, c, dd, ref);
						}
					M.BranchCount++;
				}
				// 꽃: 하나면 끝에, 여럿이면 위쪽 30 % 에 (이삭)
				const int flowers = (std::max)(1, P.FlowerCards);
				for (int f = 0; f < flowers && P.FlowerPetals > 0; ++f)
				{
					const float t = flowers == 1 ? 1.0f : 0.7f + 0.3f * (f + 0.5f) / flowers;
					const float fi = t * kSegs;
					const int i0 = (std::min)((int)fi, kSegs - 1);
					const float fr = fi - i0;
					const XMVECTOR p = XMVectorLerp(XMLoadFloat3(&nodes[i0].Pos), XMLoadFloat3(&nodes[i0 + 1].Pos), fr);
					const XMVECTOR d = XMLoadFloat3(&nodes[i0].Dir);
					const float faz = R.U() * XM_2PI;
					const float size = P.FlowerSize * (flowers == 1 ? (0.85f + 0.3f * R.U()) : (1.1f - 0.4f * t + 0.1f * R.U()));
					const float seed = FlowerSeed(R.U());
					if (Lod > 0 && flowers > 1 && (f & 1))
						continue;
					// 하나면 위 · 바깥을 보고, 이삭이면 꽃대 둘레로
					const XMVECTOR out = XMVectorSet(cosf(faz), 0.0f, sinf(faz), 0.0f);
					const XMVECTOR face = flowers == 1 ? XMVector3Normalize(XMVectorAdd(d, XMVectorScale(radial, 0.6f))) : XMVector3Normalize(XMVectorAdd(out, XMVectorScale(d, 0.4f)));
					AddFlower(XMVectorAdd(p, XMVectorScale(face, size * (flowers == 1 ? 0.05f : 0.25f))), face, size, seed, Weight1(t, len), 0.0f, wi);
				}
			}
		}

		// 야자 · 나무고사리: 줄기 끝에서 잎 (휘는 띠) 이 사방으로 — 아래쪽 (오래된) 잎은 처지고 위쪽은 선다
		void AddCrown(const std::vector<Node>& nodes, int segs, float length)
		{
			const XMVECTOR top = XMLoadFloat3(&nodes[segs].Pos);
			const float maxUp = XMConvertToRadians(P.CardSpread);
			for (int c = 0; c < P.LeafCards && M.LeafCardCount < kMaxLeafCards; ++c)
			{
				const float age = (c + 0.5f) / (std::max)(1, P.LeafCards);   // 0 = 늙은 잎 (아래)
				const float az = c * 2.39996f + R.S() * 0.25f;
				const float elev = XMConvertToRadians(-20.0f) + (maxUp - XMConvertToRadians(-20.0f)) * age + R.S() * 0.12f;
				const XMVECTOR dirH = XMVectorSet(cosf(az), 0.0f, sinf(az), 0.0f);
				const XMVECTOR tangent = XMVectorSet(-sinf(az), 0.0f, cosf(az), 0.0f);
				const XMVECTOR up = XMVector3Normalize(XMVectorAdd(XMVectorScale(dirH, cosf(elev)), XMVectorSet(0.0f, sinf(elev), 0.0f, 0.0f)));
				XMVECTOR n = XMVector3Normalize(XMVector3Cross(up, tangent));
				if (XMVectorGetY(n) < 0.0f)
					n = XMVectorNegate(n);
				float size = P.LeafCardSize * (0.8f + 0.3f * R.U());
				const float seed = LeafSeed(R.U());
				const float droop = P.Droop * (0.8f + 0.5f * (1.0f - age)) * (0.8f + 0.4f * R.U());
				WindInfo wi;
				wi.Phase1 = R.U();
				wi.Phase2 = R.U();
				if (Lod > 0)
				{
					if (c & 1)
						continue;
					size *= 1.15f;
				}
				// 잎 밑동은 줄기 축에서 조금 바깥, 잎은 1 차 가지처럼 펄럭인다
				const XMVECTOR p = XMVectorAdd(top, XMVectorScale(dirH, nodes[segs].Radius * 1.5f));
				EmitCard(p, up, n, size, seed, (std::max)(2, P.CardSegments), droop, (std::min)(1.0f, size / 4.0f), 0.0f, wi);
			}
			// 꽃 · 열매 다발 (잎 아래)
			for (int c = 0; c < P.FlowerCards && P.FlowerPetals > 0; ++c)
			{
				const float az = R.U() * XM_2PI;
				const XMVECTOR out = XMVectorSet(cosf(az), -0.3f, sinf(az), 0.0f);
				const float size = P.FlowerSize * (0.8f + 0.4f * R.U());
				const float seed = FlowerSeed(R.U());
				WindInfo wi;
				AddFlower(XMVectorAdd(top, XMVectorScale(out, nodes[segs].Radius * 2.0f)), out, size, seed, 0.3f, 0.0f, wi);
			}
			(void)length;
		}

		// 잎 법선을 수관 구 쪽으로 굽혀 (SpeedTree 처럼) 덩어리가 부드럽게 빛을 받게, 안쪽 잎은 어둡게(AO)
		void FinishLeaves()
		{
			if (LeafV.empty())
				return;
			XMVECTOR center = XMVectorZero();
			for (const TreeVertex& v : LeafV)
				center = XMVectorAdd(center, XMLoadFloat3(&v.Pos));
			center = XMVectorScale(center, 1.0f / LeafV.size());
			float radius = 0.01f;
			for (const TreeVertex& v : LeafV)
				radius = (std::max)(radius, XMVectorGetX(XMVector3Length(XMVectorSubtract(XMLoadFloat3(&v.Pos), center))));
			for (size_t i = 0; i < LeafV.size(); ++i)
			{
				TreeVertex& v = LeafV[i];
				const XMVECTOR off = XMVectorSubtract(XMLoadFloat3(&v.Pos), center);
				const float dist = XMVectorGetX(XMVector3Length(off));
				const XMVECTOR sphereN = dist > 1e-4f ? XMVectorScale(off, 1.0f / dist) : XMVectorSet(0, 1, 0, 0);
				const XMVECTOR n = XMLoadFloat3(&LeafNormals[i]);
				// 카드 면 법선과 같은 쪽 반구로 맞춘 뒤 섞는다
				const XMVECTOR nn = XMVectorGetX(XMVector3Dot(n, sphereN)) < 0.0f ? XMVectorNegate(n) : n;
				// Skeletal (잎 하나하나 · 접힌 면): 수관 쪽으로 덜 굽혀 잎마다 빛이 조금씩 다르게
				v.Normal = F3(XMVector3Normalize(XMVectorLerp(nn, sphereN, P.Skeletal ? 0.45f : 0.7f)));
				const float depth = std::clamp(dist / radius, 0.0f, 1.0f);
				const float below = std::clamp((XMVectorGetY(off) / radius) * 0.5f + 0.5f, 0.0f, 1.0f);
				// Skeletal: 가림은 수관 빛 부피 (실제 잎 밀도 — 구 근사 대신) 가 맡는다
				v.Axis.w = P.Skeletal ? 1.0f : (0.35f + 0.65f * powf(depth, 1.3f)) * (0.75f + 0.25f * below);
			}
		}
	};
}

namespace
{
	// 수관 빛 부피 (Skeletal — 차세대 규격, SpeedTree · Unreal 의 숲 빛처럼 잎 덩어리를 부피로 본다):
	//  잎 넓이를 격자 (칸 최대 24) 에 삼선형으로 뿌려 잎 넓이 밀도 (m²/m³) → 소광 σ = G (구형 잎 각 분포 0.5) × 뭉침 (송이로 모여 덜 가린다) × 밀도.
	//  칸 가운데에서 48 방향으로 격자 밖까지 걸어 투과율 e^-τ → SH L1 로 투영 (half 4 개). 셰이더가
	//   해 쪽 투과 T(L) = c0 Y0 + c1 · Y1(L) → 잎 사이로 번진 해빛 (다중 산란: 그림자 맵이 가린 안쪽 잎도 해 쪽은 밝고 반대쪽은 어둡다)
	//   하늘 보임 V(n) = c0 Y0 + 2/3 c1 · Y1(n) (코사인 가중 반구 — 환경광 가림) 을 읽는다.
	//  격자는 땅 (y = 0) 까지 — 수관 아래 줄기 · 가지도 하늘이 가려진다
	void BuildCrownVolume(const std::vector<XMFLOAT4>& splats, TreeMeshData& out)
	{
		if (splats.empty())
			return;
		XMFLOAT3 mn(FLT_MAX, FLT_MAX, FLT_MAX), mx(-FLT_MAX, -FLT_MAX, -FLT_MAX);
		for (const XMFLOAT4& s : splats)
		{
			mn = XMFLOAT3((std::min)(mn.x, s.x), (std::min)(mn.y, s.y), (std::min)(mn.z, s.z));
			mx = XMFLOAT3((std::max)(mx.x, s.x), (std::max)(mx.y, s.y), (std::max)(mx.z, s.z));
		}
		mn.y = (std::min)(mn.y, 0.0f);
		constexpr int kMaxDim = 24;
		const float ext = (std::max)((std::max)(mx.x - mn.x, mx.y - mn.y), mx.z - mn.z);
		const float cell = (std::max)(ext / (float)(kMaxDim - 2), 0.2f);   // 둘레 한 칸씩 여유 (잎 없는 칸 = 밖)
		mn = XMFLOAT3(mn.x - cell, mn.y - cell, mn.z - cell);
		const int dx = std::clamp((int)ceilf((mx.x - mn.x) / cell) + 1, 2, kMaxDim);
		const int dy = std::clamp((int)ceilf((mx.y - mn.y) / cell) + 1, 2, kMaxDim);
		const int dz = std::clamp((int)ceilf((mx.z - mn.z) / cell) + 1, 2, kMaxDim);
		const size_t count = (size_t)dx * dy * dz;
		auto at = [&](int x, int y, int z) { return ((size_t)z * dy + y) * dx + x; };

		// 잎 넓이 → 칸 (칸 가운데 사이 삼선형)
		std::vector<float> area(count, 0.0f);
		const float inv = 1.0f / cell;
		for (const XMFLOAT4& s : splats)
		{
			const float gx = (s.x - mn.x) * inv - 0.5f, gy = (s.y - mn.y) * inv - 0.5f, gz = (s.z - mn.z) * inv - 0.5f;
			const int ix = (int)floorf(gx), iy = (int)floorf(gy), iz = (int)floorf(gz);
			const float fx = gx - ix, fy = gy - iy, fz = gz - iz;
			for (int c = 0; c < 8; ++c)
			{
				const int x = std::clamp(ix + (c & 1), 0, dx - 1), y = std::clamp(iy + ((c >> 1) & 1), 0, dy - 1), z = std::clamp(iz + ((c >> 2) & 1), 0, dz - 1);
				const float w = ((c & 1) ? fx : 1.0f - fx) * (((c >> 1) & 1) ? fy : 1.0f - fy) * (((c >> 2) & 1) ? fz : 1.0f - fz);
				area[at(x, y, z)] += s.w * w;
			}
		}
		// 소광 (1/m) — 축마다 (1 2 1) 로 한 번 흐리게 (칸 경계가 계단으로 보이지 않게)
		constexpr float kExtinction = 0.5f * 0.6f;   // G × 뭉침
		std::vector<float> sigma(count), tmp(count);
		for (size_t i = 0; i < count; ++i)
			sigma[i] = area[i] * inv * inv * inv * kExtinction;
		for (int axis = 0; axis < 3; ++axis)
		{
			const int n[3] = { dx, dy, dz };
			for (int z = 0; z < dz; ++z)
				for (int y = 0; y < dy; ++y)
					for (int x = 0; x < dx; ++x)
					{
						int p[3] = { x, y, z };
						const int c = p[axis];
						p[axis] = (std::max)(c - 1, 0);
						const float a = sigma[at(p[0], p[1], p[2])];
						p[axis] = (std::min)(c + 1, n[axis] - 1);
						const float b = sigma[at(p[0], p[1], p[2])];
						tmp[at(x, y, z)] = (a + 2.0f * sigma[at(x, y, z)] + b) * 0.25f;
					}
			sigma.swap(tmp);
		}

		// 방향 48 개 (피보나치 구)
		constexpr int kDirs = 48;
		XMFLOAT3 dirs[kDirs];
		for (int i = 0; i < kDirs; ++i)
		{
			const float y = 1.0f - (i + 0.5f) * 2.0f / kDirs;
			const float r = sqrtf((std::max)(0.0f, 1.0f - y * y));
			const float a = i * 2.39996323f;
			dirs[i] = XMFLOAT3(cosf(a) * r, y, sinf(a) * r);
		}
		const float step = cell * 0.7f;
		const float sizeX = dx * cell, sizeY = dy * cell, sizeZ = dz * cell;
		out.Crown.assign(count * 4, 0);
		std::vector<int> slices(dz);
		for (int z = 0; z < dz; ++z)
			slices[z] = z;
		std::for_each(std::execution::par, slices.begin(), slices.end(), [&](int z) {
			for (int y = 0; y < dy; ++y)
				for (int x = 0; x < dx; ++x)
				{
					const float cx = (x + 0.5f) * cell, cy = (y + 0.5f) * cell, cz = (z + 0.5f) * cell;   // 격자 안 좌표 (m)
					float sh[4] = {};
					for (const XMFLOAT3& d : dirs)
					{
						float tau = 0.0f;
						for (float t = step * 0.5f; tau < 9.0f; t += step)
						{
							const float px = cx + d.x * t, py = cy + d.y * t, pz = cz + d.z * t;
							if (px < 0.0f || py < 0.0f || pz < 0.0f || px >= sizeX || py >= sizeY || pz >= sizeZ)
								break;
							tau += sigma[at((std::min)((int)(px * inv), dx - 1), (std::min)((int)(py * inv), dy - 1), (std::min)((int)(pz * inv), dz - 1))] * step;
						}
						const float T = expf(-tau);
						sh[0] += T * 0.282095f;
						sh[1] += T * 0.488603f * d.x;
						sh[2] += T * 0.488603f * d.y;
						sh[3] += T * 0.488603f * d.z;
					}
					const size_t o = at(x, y, z) * 4;
					for (int k = 0; k < 4; ++k)
						out.Crown[o + k] = DirectX::PackedVector::XMConvertFloatToHalf(sh[k] * (4.0f * XM_PI / kDirs));
				}
		});
		// 진단: 잎 자리 (가장 가까운 칸) 의 위 하늘 보임 · 사방 평균 투과
		double skySum = 0.0, tSum = 0.0;
		for (const XMFLOAT4& s : splats)
		{
			const int x = std::clamp((int)((s.x - mn.x) * inv), 0, dx - 1), y = std::clamp((int)((s.y - mn.y) * inv), 0, dy - 1), z = std::clamp((int)((s.z - mn.z) * inv), 0, dz - 1);
			const size_t o = at(x, y, z) * 4;
			const float c0 = DirectX::PackedVector::XMConvertHalfToFloat(out.Crown[o]), c1y = DirectX::PackedVector::XMConvertHalfToFloat(out.Crown[o + 2]);
			skySum += std::clamp(c0 * 0.282095f + 0.325735f * c1y, 0.0f, 1.0f);
			tSum += c0 * 0.282095f;
		}
		out.CrownLeafStats = XMFLOAT2((float)(skySum / splats.size()), (float)(tSum / splats.size()));
		out.CrownMin = mn;
		out.CrownCell = cell;
		out.CrownDims[0] = dx;
		out.CrownDims[1] = dy;
		out.CrownDims[2] = dz;
	}
}

namespace TreeGenerator
{
	void Generate(const TreeParams& params, TreeMeshData& out, int lod)
	{
		out = TreeMeshData();
		TreeParams p = params;
		p.Levels = std::clamp(p.Levels, 0, 3);
		p.RadialSegments = std::clamp(p.RadialSegments, 3, 32);
		p.LeafCards = std::clamp(p.LeafCards, 0, 64);
		p.Height = (std::max)(p.Height, 0.1f);
		p.Radius = (std::max)(p.Radius, 0.005f);
		for (auto& l : p.L)
			l.Count = std::clamp(l.Count, 0, 80);

		p.CardSegments = std::clamp(p.CardSegments, 1, 8);
		p.Stems = std::clamp(p.Stems, 0, 32);
		p.FlowerCards = std::clamp(p.FlowerCards, 0, 32);
		p.Skeletal = p.Skeletal && p.Shape == TreeParams::Form::Tree;   // 본 체인은 가지가 있는 꼴만 (1 단계)

		Builder b(p, out, lod);
		const float lean = XMConvertToRadians(p.Lean);
		const XMVECTOR dir = XMVectorSet(0.0f, cosf(lean), sinf(lean), 0.0f);
		WindInfo wi;
		switch (p.Shape)
		{
		case TreeParams::Form::Grass:
		case TreeParams::Form::Fern:
		case TreeParams::Form::Rosette:
			b.AddBaseCards();   // 줄기 없이 밑동에서 잎
			break;
		case TreeParams::Form::Flower:
			b.AddBaseCards();   // 밑동 잎 + 꽃대 · 꽃
			b.AddStems();
			break;
		default:
			if (p.Skeletal && p.Stems > 1)
			{
				// 덤불: 밑동 둘레 (반지름의 1.5 배 안) 에서 줄기 여러 개 — 황금각으로 돌며 CardSpread 만큼 바깥으로 눕고, 높이 · 굵기가 조금씩 다르다.
				//  줄기마다 본 체인 (뿌리 본 여럿). 줄기 난수는 따로 (가지 모양과 섞이지 않게)
				Rng sr(p.Seed * 13 + 5);
				const int stems = std::clamp(p.Stems, 2, 32);
				for (int s = 0; s < stems; ++s)
				{
					const float az = s * 2.39996f + sr.S() * 0.4f;
					const float lean = XMConvertToRadians(p.CardSpread) * (0.35f + 0.65f * sr.U());
					const float off = p.Radius * 1.5f * sqrtf(sr.U());
					const XMVECTOR base = XMVectorSet(cosf(az) * off, -0.1f, sinf(az) * off, 0.0f);
					const XMVECTOR sd = XMVectorSet(sinf(lean) * cosf(az), cosf(lean), sinf(lean) * sinf(az), 0.0f);
					const float h = p.Height * (0.65f + 0.35f * sr.U());
					const float r = p.Radius * (0.6f + 0.4f * sr.U());
					b.Grow(0, base, sd, h + 0.1f, r, r * std::clamp(p.TipRadius, 0.01f, 1.0f), wi);
				}
			}
			else if (p.Skeletal)   // 판근이 땅에 묻히게 0.3 m 아래에서 시작
				b.Grow(0, XMVectorSet(0.0f, -0.3f, 0.0f, 0.0f), dir, p.Height + 0.3f, p.Radius, p.Radius * std::clamp(p.TipRadius, 0.01f, 1.0f), wi);
			else
				b.Grow(0, XMVectorZero(), dir, p.Height, p.Radius, p.Radius * std::clamp(p.TipRadius, 0.01f, 1.0f), wi);
			break;
		}
		b.FinishLeaves();
		if (p.Skeletal)
			b.FinishBones();
		if (p.Skeletal && lod == 0)   // LOD1 은 같은 모양 — LOD0 의 격자를 같이 쓴다 (TreeRenderer 의 본 묶음)
			BuildCrownVolume(b.LeafSplat, out);

		// 수피 다음에 잎을 이어 붙인다
		out.BarkIndexCount = (uint32_t)out.Indices.size();
		const uint32_t leafBase = (uint32_t)out.Vertices.size();
		out.Vertices.insert(out.Vertices.end(), b.LeafV.begin(), b.LeafV.end());
		for (uint32_t i : b.LeafI)
			out.Indices.push_back(i + leafBase);
		out.LeafIndexCount = (uint32_t)out.Indices.size() - out.BarkIndexCount;

		// 줄기 흔들림 가중치 = (높이 / 나무 높이)², 범위. 밑동 잎 꼴 (풀 · 고사리 …) 은 실제로 가장 높은 곳이 1
		if (p.Shape == TreeParams::Form::Grass || p.Shape == TreeParams::Form::Fern || p.Shape == TreeParams::Form::Rosette || p.Shape == TreeParams::Form::Flower)
		{
			float top = 0.05f;
			for (const TreeVertex& v : out.Vertices)
				top = (std::max)(top, v.Pos.y);
			p.Height = top;
		}
		XMVECTOR mn = XMVectorReplicate(FLT_MAX), mx = XMVectorReplicate(-FLT_MAX);
		for (TreeVertex& v : out.Vertices)
		{
			const float h = std::clamp(v.Pos.y / p.Height, 0.0f, 1.5f);
			if (!p.Skeletal)   // Skeletal 은 x = 본 번호
				v.Wind.x = h * h;
			mn = XMVectorMin(mn, XMLoadFloat3(&v.Pos));
			mx = XMVectorMax(mx, XMLoadFloat3(&v.Pos));
		}
		if (!out.Vertices.empty())
		{
			XMStoreFloat3(&out.BoundsMin, mn);
			XMStoreFloat3(&out.BoundsMax, mx);
		}
	}
}
