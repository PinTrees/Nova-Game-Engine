#pragma once
#include "TreeGenerator.h"

// 나무 한 종류의 모든 설정 (모양 + 수피·잎 색 + 바람 + LOD).
//  Tree 컴포넌트 하나 = TreeDesc 하나, 지형의 나무 프로토타입 하나 = TreeDesc 하나.
//  같은 설정(Hash)의 나무는 TreeRenderer 가 메시·임포스터를 같이 쓰고 인스턴싱으로 한 번에 그린다.
struct TreeDesc
{
	// ---- 모양 (바꾸면 메시를 다시 만든다)
	TreeParams Params;
	int Preset = 0;

	// ---- 수피 (감마 색)
	XMFLOAT4 BarkColor = { 0.36f, 0.29f, 0.23f, 1.0f };
	XMFLOAT4 MossColor = { 0.33f, 0.42f, 0.16f, 1.0f };
	float Moss = 0.35f;
	float RidgeDepth = 0.6f;
	float RidgeFrequency = 16.0f;
	float BarkSmoothness = 0.15f;
	float BarkFleck = 0.2f;
	// 수피 무늬 (구운 균열 타일 위에 셰이더가 식으로 더한다 — 법선 · 색): 0 균열만, 1 마디 고리 (대나무 · 야자 잎 자국),
	//  2 세로 골 (선인장), 3 잎자루 밑 (대추야자 — 엇갈린 비늘)
	enum class BarkPattern { Cracks, Rings, Ribs, LeafBases };
	// Skeletal (텍스처 없는 수피, 44 의 TreeProcBark — gTreeProc.y): 종마다 판 · 골 · 무늬
	//  Oak = 판과 깊은 골, Beech = 매끈한 회색 (지의류 얼룩), Birch = 흰 껍질 + 가로 껍질눈 · 밑동 검은 골, Maple = 잘게 얽힌 얕은 골,
	//  Pine = 아래는 두꺼운 판 · 위는 얇게 벗겨지는 주황 껍질, Spruce = 얇은 비늘
	enum class ProcBark { Oak, Beech, Birch, Maple, Pine, Spruce };
	static constexpr int kProcBarks = 6;
	ProcBark BarkStyle = ProcBark::Oak;
	XMFLOAT4 BarkAccent = { 0.08f, 0.07f, 0.06f, 1.0f };   // Skeletal 무늬 색 (감마): 자작 껍질눈 · 밑동 검은 골, 소나무 위쪽 주황 껍질
	BarkPattern Pattern = BarkPattern::Cracks;
	float PatternSpacing = 0.3f;   // 고리 간격 · 비늘 높이 (m) / 골 수 (둘레 1 m 당)
	float PatternDepth = 0.5f;     // 깊이 (0 ~ 1)
	XMFLOAT4 PatternColor = { 0.6f, 0.6f, 0.5f, 1.0f };   // 마디 · 골 · 비늘 가장자리 색 (감마)
	// 수피 사진 재질 (텍스처 팩 bark/…): "" = 자동 (종에 맞게 — 침엽수 fir · 자작 smooth-light · 이끼 mossy · 매끈 smooth · 그 밖 oak …),
	//  "procedural" = 식으로 구운 균열만. 무늬 (고리 · 골 · 비늘) 가 있는 종 (대나무 · 선인장 · 야자) 은 늘 식으로
	std::string BarkMaterial;

	// ---- 잎 (감마 색)
	XMFLOAT4 LeafColor = { 0.24f, 0.42f, 0.11f, 1.0f };
	XMFLOAT4 LeafColor2 = { 0.45f, 0.53f, 0.13f, 1.0f };
	float LeafVariation = 0.6f;
	float LeafTransmission = 0.6f;
	// 수관 빛 부피 (Skeletal): 잎 덩어리를 부피로 — 안쪽 · 아래 환경광 가림 + 잎 사이로 번진 해빛 (1 = 계산 그대로, 0 = 끔)
	float CrownLight = 1.0f;
	float LeafSmoothness = 0.35f;
	float LeafLength = 0.34f;   // 카드 안 잎 길이 (카드 비율)

	// ---- 꽃 (Params.FlowerPetals > 0, 감마 색)
	XMFLOAT4 FlowerColor = { 0.92f, 0.85f, 0.9f, 1.0f };    // 꽃잎
	XMFLOAT4 FlowerCenter = { 0.95f, 0.75f, 0.15f, 1.0f };  // 가운데 (꽃술)

	// ---- 바람
	float WindStrength = 0.5f;
	float WindDirection = 30.0f;   // 도 (Y 축 회전, 0 = +Z)
	float TrunkSway = 0.25f;       // m (높이 9 m 나무 기준)
	float BranchSway = 0.2f;
	float LeafFlutter = 0.03f;
	// 바람 — Skeletal (본 · GPU 동역학, 70. TreeWind.fx). Unreal Dynamic Wind 처럼 물리 단위: 풍속 (m/s) 의 제곱으로 가지를 민다
	float WindSpeed = 5.0f;        // m/s
	float WindResponse = 1.0f;     // 바람에 휘는 정도 (1 = 계산 그대로)
	float Stiffness = 1.0f;        // 1 보다 크면 빠르고 덜 휜다 (고유 진동수 배율)
	float Gust = 0.5f;             // 돌풍 (풍속이 흔들리는 비율, 0 ~ 1)

	// ---- LOD (카메라 거리, m. 나무 크기 배율로 나눈 거리로 비교)
	float LodDistance = 35.0f;         // 전체 메시 → 중간 메시
	float BillboardDistance = 90.0f;   // 중간 메시 → 임포스터
	float CullDistance = 800.0f;       // 이 거리부터 그리지 않음

	bool CastShadows = true;
	// 임포스터를 같이 쓰는 키 (0 = Hash). 저장하지 않는다 — PCG 의 같은 종 변형들이 한 장을 쓴다 (VRAM)
	size_t ImpostorKey = 0;

	void ApplyPreset(int preset);   // PlantLibrary 의 종: 모양 + 색 (seed 는 그대로)
	nlohmann::json ToJson() const;
	void FromJson(const nlohmann::json& j);
	// Inspector (Preset / Seed / Trunk / Branches / Leaves / Bark / Wind / LOD). 바뀌면 true
	bool DrawInspector(const char* statsText = nullptr);

	// 메시 키 = 모양만, Hash = 모양 + 보이는 값 전체 (같으면 한 번에 그린다)
	const std::string& MeshKey() const;
	size_t Hash() const;
	void Invalidate() { m_KeyDirty = true; }

private:
	mutable std::string m_MeshKey;
	mutable size_t m_Hash = 0;
	mutable bool m_KeyDirty = true;
};
