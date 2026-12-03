#pragma once
#include <vector>
#include <string>
#include <nlohmann/json.hpp>

// NOVA 나무 생성기 (SpeedTree / Weber-Penn 방식의 절차적 나무)
//  - 줄기 → 가지(1~3 단계)를 재귀로 키운다. 가지는 휘어진 관(링을 이은 원통), 자식 가지는 황금각(137.5°)으로 돌려 붙인다
//  - 수관(Crown) 모양 함수가 높이에 따라 가지 길이를 정한다 (원뿔, 구, 반구, 원기둥, 불꽃 …)
//  - 마지막 단계 가지에 잎 카드를 붙인다. 잎 모양은 셰이더가 식(SDF)으로 그리므로 텍스처가 없다
//  - 정점마다 바람 가중치/위상을 넣어 셰이더가 계층 흔들림을 계산한다 (44. TreeCommon.fx)
//  - 자라는 꼴 (Form): 나무 · 덤불 (Tree) 말고도 야자 (줄기 끝 잎 다발), 풀 · 고사리 · 로제트 (밑동에서 잎 카드), 꽃 (꽃대 + 꽃) —
//    모든 식생을 같은 생성기 · 셰이더 · LOD · 바람으로 (PlantLibrary 의 기후대별 종 100 여 개)
struct TreeParams
{
	enum class Crown { Conical, Spherical, Hemispherical, Cylindrical, TaperedCylindrical, Flame, InverseConical };
	// Blade = 풀잎 (밑에서 부채꼴), Frond = 깃꼴 잎 (가운데 잎줄기 + 작은 잎 — 고사리 · 야자), Round = 둥근 잎, Lobed = 갈래 잎 (단풍 · 참나무), Scale = 비늘잎 (측백)
	enum class LeafShape { Broad, Oval, Needle, Blade, Frond, Round, Lobed, Scale };
	static constexpr int kLeafShapes = 8;
	enum class Form { Tree, Palm, Grass, Fern, Rosette, Flower };
	static constexpr int kForms = 6;

	int Seed = 1;
	Form Shape = Form::Tree;
	// ---- 줄기
	float Height = 9.0f;
	float Radius = 0.32f;
	float TipRadius = 0.25f;       // 끝 반지름 / 밑동 반지름
	float Flare = 0.6f;            // 뿌리 쪽 퍼짐
	float Gnarl = 0.2f;            // 휘어짐
	float Lean = 0.0f;             // 기울기 (도)
	int RadialSegments = 10;
	Crown CrownShape = Crown::Spherical;

	// ---- 가지 단계 (1 = 줄기에서 난 가지, 2 = 그 가지에서 난 가지 …)
	struct Level
	{
		int Count = 10;            // 부모 하나에 붙는 수
		float Start = 0.3f;        // 부모 길이의 이 비율부터 붙는다
		float Angle = 50.0f;       // 부모와의 각 (도)
		float AngleVariance = 12.0f;
		float Length = 0.5f;       // 부모 길이에 대한 비율
		float LengthVariance = 0.2f;
		float Gravity = 0.15f;     // 아래로 처짐
		float Up = 0.1f;           // 위로 향하는 경향
		float Radius = 0.5f;       // 부모의 그 지점 반지름에 대한 비율
		float Gnarl = 0.25f;
	};
	int Levels = 2;
	Level L[3];

	// ---- 잎 (카드)
	LeafShape Leaf = LeafShape::Broad;
	int LeafCards = 7;             // 마지막 단계 가지 하나에 붙는 카드 수
	int LeavesPerCard = 5;         // 카드 한 장에 그리는 잎 수 (셰이더)
	float LeafCardSize = 0.8f;     // 카드 한 변 (m)
	// 저장하지 않는 입력: 잎 텍스처의 잎 길이(TreeDesc::LeafLength). 카드를 잎이 덮인 모양(TreeTextures::LeafCardHull)으로 자를 때 쓴다
	float LeafLengthForHull = -1.0f;   // < 0 이면 사각형 카드
	float LeafStart = 0.3f;        // 가지 길이의 이 비율부터 잎
	int CardSegments = 1;          // 잎 카드 마디 (2 이상이면 길이 방향으로 휘는 띠 — 풀잎 · 고사리 · 야자 잎)
	float Droop = 0.0f;            // 카드 끝이 아래로 휘는 정도 (라디안, 마디마다 나눠 굽힌다)
	float CardSpread = 45.0f;      // 밑동 카드 (Grass · Fern · Rosette · Flower 잎) 가 세로에서 벌어지는 각 (도) / Palm 잎이 위로 서는 각

	// ---- 꽃 (잎 아틀라스 칸 3 = 꽃잎 무늬, 꽃 카드는 그 칸만 쓴다)
	int FlowerPetals = 0;          // 0 = 꽃 없음
	int FlowerCards = 0;           // Tree: 마지막 단계 가지마다, Flower: 꽃대마다 꽃 카드 수
	float FlowerSize = 0.12f;      // 꽃 카드 한 변 (m)
	int Stems = 0;                 // Flower: 꽃대 수 (밑동에서)

	// ---- 차세대 식생 규격 (docs/FOLIAGE_NEXTGEN.md): 가지마다 본 체인 + GPU 바람 동역학 (70. TreeWind.fx) + 텍스처 없는 수피 · 잎.
	//  켜면 메시도 달라진다 — 잎 카드 하나 = 잎 하나 (접힌 잎몸 · 잎자루), 뿌리 판근 · 가지 목 (자식 가지가 부모 안에서 나와 퍼짐).
	//  정점의 Wind 칸 뜻이 바뀐다: x · y = 본 번호 둘, z = 첫 본 가중, w = 잎 떨림 가중 (TreeVertex)
	bool Skeletal = false;
	// Skeletal 의 잎 꼴 (종마다): 생성기의 잎 배치 · 카드 비율과 셰이더의 잎 모양 · 잎맥 (44 · 32 — gTreeProc.z)
	//  Oak = 갈래 잎 송이 (새순 끝), Beech = 달걀꼴 · 물결 가장자리 · 두 줄 어긋나기, Birch = 세모꼴 겹톱니 · 처진 잔가지에 어긋나기,
	//  Maple = 손바닥 꼴 다섯 갈래 · 마주나기 · 긴 잎자루, Pine = 바늘잎 다발 (가지 끝 쪽 솔), Spruce = 짧은 바늘잎이 잔가지 둘레를 빙 둘러 (병 솔),
	//  Elliptic = 가장자리가 매끈한 타원 잎 (회양목 · 만병초 — 윤기), Hazel = 둥근 잎 · 겹톱니 · 끝이 짧게 뾰족 (개암),
	//  Grass = 풀잎 묶음 (LeavesPerCard 장 — 땅 식물), Fern = 고사리 잎 (가운데 잎줄기 양쪽 작은 잎 LeavesPerCard 쌍). 꽃 카드는 꼴과 상관없이 꽃잎
	enum class ProcLeaf { Oak, Beech, Birch, Maple, Pine, Spruce, Elliptic, Hazel, Grass, Fern };
	static constexpr int kProcLeaves = 10;
	ProcLeaf LeafStyle = ProcLeaf::Oak;
	// 텍스처 없는 표면만 (본 없이 — 풀 · 고사리 · 꽃 · 잎 송이 같은 땅 식물: 예전 정점 바람 그대로, 잎 모양 · 꽃잎은 셰이더 식). Skeletal 은 늘 켜짐
	bool ProcSurface = false;
	bool Procedural() const { return Skeletal || ProcSurface; }
	// 잎 배치 (넓은 잎): Auto = 꼴의 기본 (참나무 송이, 너도밤 · 개암 두 줄, 자작 나선, 단풍 · 타원 잎 마주나기),
	//  Rosette = 새순 끝에 송이 (만병초처럼 돌려나기), TwoRanked = 두 줄 어긋나기 (납작한 잎 가지), Spiral = 나선 어긋나기, Opposite = 십자 마주나기
	enum class LeafArrangement { Auto, Rosette, TwoRanked, Spiral, Opposite };
	static constexpr int kLeafArrangements = 5;
	LeafArrangement Arrangement = LeafArrangement::Auto;
	// Skeletal 덤불: Stems > 1 이면 밑동에서 줄기 여러 개 (줄기마다 본 체인 · 가지), CardSpread = 줄기가 바깥으로 눕는 각 (도)

	void ApplyPreset(int preset);  // PlantLibrary 의 종 (모양만, seed 는 그대로)
	static const char* const* PresetNames(int& count);

	nlohmann::json ToJson() const;
	void FromJson(const nlohmann::json& j);
};

// 나무 한 그루의 정점 (80 바이트). 셰이더 TreeVertexIn 과 같은 배치
struct TreeVertex
{
	XMFLOAT3 Pos;
	XMFLOAT3 Normal;
	XMFLOAT2 UV;
	XMFLOAT4 Wind;      // x 줄기 가중, y 1차 가지 가중, z 2차 가지 가중, w 잎 떨림 가중 (Skeletal: x · y 본 번호, z 첫 본 가중, w 잎 떨림)
	XMFLOAT4 Axis;      // xyz 가지 방향 / 카드 위쪽, w AO
	XMFLOAT4 Phase;     // x 1차 위상, y 2차 위상, z 잎 무늬 시드
};

// 본 하나 (Skeletal — 가지 체인의 한 마디). 모든 값은 나무 물체 공간 · 바인드 자세 (70. TreeWind.fx 가 시뮬레이션)
struct TreeBone
{
	XMFLOAT3 Joint;            // 이 본이 도는 점 (마디 시작)
	int Parent = -1;           // 부모 본 (-1 = 뿌리)
	XMFLOAT3 Dir;              // 본 방향 (단위)
	float Length = 0.0f;       // m
	float Radius = 0.0f;       // 마디 시작 반지름 (m) — 떨림 · 강성
	int Level = 0;             // 0 줄기, 1 ~ 3 가지 단계
	// 매달린 것 전부 (이 본과 그 아래 본 · 잎): 질량 · 바람 받는 넓이 · 질량 중심 · 압력 중심 (Unreal Dynamic Wind 와 같은 생각)
	float Mass = 0.0f;         // kg
	float DragArea = 0.0f;     // m² (잎은 서로 가리는 몫을 뺀 값)
	XMFLOAT3 CenterOfMass;     // 물체 공간
	XMFLOAT3 CenterOfPressure; // 물체 공간
	float Frequency = 1.0f;    // 고유 진동수 (Hz) — 가지 체인 (외팔보) 에서
	float MaxBend = 0.5f;      // 이 본이 휘는 한계 (라디안) = 체인 한계 × 본 길이 / 체인 길이
};

struct TreeMeshData
{
	std::vector<TreeVertex> Vertices;   // 수피 정점 다음에 잎 정점
	std::vector<uint32_t> Indices;      // 수피 삼각형 다음에 잎 삼각형
	uint32_t BarkIndexCount = 0;
	uint32_t LeafIndexCount = 0;
	int BranchCount = 0;
	int LeafCardCount = 0;
	XMFLOAT3 BoundsMin = { 0, 0, 0 }, BoundsMax = { 0, 0, 0 };
	std::vector<TreeBone> Bones;        // Skeletal 일 때만 (부모가 늘 앞에 — 부모 번호 < 자기 번호)
	// 수관 빛 부피 (Skeletal): 잎 넓이 밀도 격자 → 칸마다 사방 투과율의 SH L1 (c0, c1 xyz — half 4 개).
	//  셰이더가 정점마다 해 쪽 투과 (잎 사이로 번진 빛) · 하늘 보임 (환경광 가림) 을 읽는다. 격자는 잎이 있는 곳 + 땅까지
	std::vector<uint16_t> Crown;        // 칸 (x 가 가장 빠르게, 다음 y, z) × 4 half
	XMFLOAT3 CrownMin = { 0, 0, 0 };    // 물체 공간 격자 시작 (칸 0 의 모서리)
	float CrownCell = 0.0f;             // 칸 한 변 (m), 0 = 격자 없음
	int CrownDims[3] = { 0, 0, 0 };
	XMFLOAT2 CrownLeafStats = { 0, 0 }; // 잎 자리의 평균 (위 하늘 보임, 사방 평균 투과) — 진단 로그
};

namespace TreeGenerator
{
	// lod 0 = 전체, 1 = 중간 단계 (링 변·잔가지·잎 카드를 줄임, 같은 seed 면 모양은 같다)
	void Generate(const TreeParams& params, TreeMeshData& out, int lod = 0);
}
