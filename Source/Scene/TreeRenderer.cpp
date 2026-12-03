#include "pch.h"
#include "WeatherState.h"
#include "RenderLayers.h"
#include "TreeRenderer.h"
#include "SceneStreaming.h"
#include <mutex>
#include <unordered_set>
#include <unordered_set>
#include "Tree.h"
#include "TreeTextures.h"
#include "Terrain.h"
#include "TerrainData.h"
#include "Transform.h"
#include "Effects.h"
#include "RenderManager.h"
#include "UMaterial.h"
#include "Profiler.h"
#include "SceneCulling.h"
#include "OcclusionCulling.h"
#include "ShadowRenderer.h"
#include "TextureLibrary.h"
#include "ImageIO.h"
#include "ResourceManager.h"
#include <chrono>
#include <map>
#include <unordered_map>

namespace
{
	float s_Time = 0.0f;
	TreeRenderer::Stats s_Stats[2];

	// ================================================================ 메시 (모양 + LOD 마다 하나)
	struct GpuMesh
	{
		ComPtr<GfxBuffer> VB, IB;
		uint32 BarkIndexCount = 0, LeafIndexCount = 0;
		int VertexCount = 0, BranchCount = 0, LeafCardCount = 0;
		Vec3 BoundsMin, BoundsMax;
		std::vector<XMFLOAT3> Positions;
		std::vector<uint32_t> Indices;
		std::vector<TreeBone> Bones;   // Skeletal (LOD0 의 본을 시뮬레이션이 쓴다 — LOD1 도 같은 본 번호)
		// 수관 빛 부피 (Skeletal LOD0 — LOD1 도 같이 쓴다): 칸마다 투과율 SH L1 (half 4 개)
		std::vector<uint16_t> Crown;
		XMFLOAT4 CrownMin = { 0, 0, 0, 0 };    // xyz 격자 시작, w 1 / 칸 크기
		XMFLOAT4 CrownDims = { 0, 0, 0, 0 };   // xyz 칸 수
		XMFLOAT2 CrownLeafStats = { 0, 0 };    // 잎 자리 평균 (위 하늘 보임, 사방 투과) — 진단
		uint32_t LastFrame = 0;   // 마지막으로 쓴 프레임 (캐시에서 버릴 때)
	};
	std::map<std::string, std::shared_ptr<GpuMesh>> s_Meshes;

	// 잎 카드 모양(잎 텍스처의 잎 길이에 따른 외곽)도 메시에 들어가므로 키에 넣는다
	void MakeMeshKey(const TreeDesc& desc, int lod, std::string& key)
	{
		char tail[32];
		snprintf(tail, sizeof(tail), "%s#L%d", lod ? "#1" : "#0", (int)roundf(desc.LeafLength * 100.0f));
		key.assign(desc.MeshKey());
		key.append(tail);
	}

	// 씬 스트리밍: 백그라운드 잡이 미리 만든 메시 데이터 (GetMesh 는 생성 없이 GPU 버퍼만) — 잡 · 메인이 함께 쓴다
	std::mutex s_PreLock;
	std::unordered_map<std::string, std::shared_ptr<TreeMeshData>> s_Pregenerated;
	std::unordered_set<std::string> s_PrePending;

	std::shared_ptr<GpuMesh> GetMesh(const TreeDesc& desc, int lod)
	{
		// 키는 다시 쓰는 버퍼에 (찾을 때마다 임시 문자열을 만들지 않게 — 나무 종류 x 패스마다 프레임당 수십 번이었다)
		thread_local std::string key;
		MakeMeshKey(desc, lod, key);
		const uint32_t frame = SceneCulling::FrameIndex();
		if (auto it = s_Meshes.find(key); it != s_Meshes.end())
		{
			it->second->LastFrame = frame;
			return it->second;
		}

		const auto t0 = std::chrono::steady_clock::now();
		std::shared_ptr<TreeMeshData> pre;
		{
			std::lock_guard<std::mutex> guard(s_PreLock);
			if (auto it = s_Pregenerated.find(key); it != s_Pregenerated.end())
			{
				pre = std::move(it->second);
				s_Pregenerated.erase(it);
			}
		}
		TreeMeshData generated;
		if (!pre)
		{
			TreeParams params = desc.Params;
			params.LeafLengthForHull = desc.Params.Procedural() ? -1.0f : desc.LeafLength;   // 텍스처 없는 잎은 사각 카드 (아틀라스 외곽으로 자르지 않는다)
			TreeGenerator::Generate(params, generated, lod);
		}
		const TreeMeshData& data = pre ? *pre : generated;
		auto mesh = std::make_shared<GpuMesh>();
		mesh->BarkIndexCount = data.BarkIndexCount;
		mesh->LeafIndexCount = data.LeafIndexCount;
		mesh->VertexCount = (int)data.Vertices.size();
		mesh->BranchCount = data.BranchCount;
		mesh->LeafCardCount = data.LeafCardCount;
		mesh->BoundsMin = Vec3(data.BoundsMin.x, data.BoundsMin.y, data.BoundsMin.z);
		mesh->BoundsMax = Vec3(data.BoundsMax.x, data.BoundsMax.y, data.BoundsMax.z);
		mesh->Positions.reserve(data.Vertices.size());
		for (const TreeVertex& v : data.Vertices)
			mesh->Positions.push_back(v.Pos);
		mesh->Indices = data.Indices;
		mesh->Bones = data.Bones;
		if (!data.Crown.empty() && data.CrownCell > 0.0f)
		{
			mesh->Crown = data.Crown;
			mesh->CrownMin = XMFLOAT4(data.CrownMin.x, data.CrownMin.y, data.CrownMin.z, 1.0f / data.CrownCell);
			mesh->CrownDims = XMFLOAT4((float)data.CrownDims[0], (float)data.CrownDims[1], (float)data.CrownDims[2], 0.0f);
			mesh->CrownLeafStats = data.CrownLeafStats;
		}
		if (!data.Vertices.empty() && !data.Indices.empty())
		{
			auto device = Application::GetI()->GetDevice();
			D3D11_BUFFER_DESC bd = {};
			bd.Usage = D3D11_USAGE_IMMUTABLE;
			bd.ByteWidth = (UINT)(sizeof(TreeVertex) * data.Vertices.size());
			bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
			D3D11_SUBRESOURCE_DATA init = { data.Vertices.data(), 0, 0 };
			device->CreateBuffer(&bd, &init, mesh->VB.GetAddressOf());
			bd.ByteWidth = (UINT)(sizeof(uint32_t) * data.Indices.size());
			bd.BindFlags = D3D11_BIND_INDEX_BUFFER;
			init.pSysMem = data.Indices.data();
			device->CreateBuffer(&bd, &init, mesh->IB.GetAddressOf());
		}
		const float ms = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count();
		EditorLog::Write("Tree", "%s seed %d LOD%d: %d vertices, %u triangles, %d branches, %d leaf cards, %d bones (%.1f ms)", pre ? "uploaded (generated in the background)" : "generated",
			desc.Params.Seed, lod, mesh->VertexCount, (unsigned)(data.Indices.size() / 3), mesh->BranchCount, mesh->LeafCardCount, (int)data.Bones.size(), ms);

		// 슬라이더를 끌면 모양이 많이 생기므로 버리되, 최근 600 프레임 안에 쓴 것은 남긴다 — 식생 종 100 여 개 x 변형 x LOD 라
		//  예전처럼 64 개 넘으면 잡힌 곳 없는 것을 다 버리면, 프레임마다 버리고 다시 만들었다 (50 km 월드 616 ms)
		mesh->LastFrame = frame;
		if (s_Meshes.size() > 256)
			for (auto it = s_Meshes.begin(); it != s_Meshes.end();)
				it = it->second.use_count() == 1 && frame - it->second->LastFrame > 600u ? s_Meshes.erase(it) : std::next(it);
		s_Meshes[key] = mesh;
		return mesh;
	}

	// ================================================================ 효과 변수
	struct TreeVars
	{
		FxEffect* Fx = nullptr;
		FxTechnique* Bark = nullptr;
		FxTechnique* Leaf = nullptr;
		FxTechnique* Impostor = nullptr;
		FxTechnique* BarkBake = nullptr;
		FxTechnique* LeafBake = nullptr;
		FxVar* Wind = nullptr;
		FxVar* WindParams = nullptr;
		FxVar* BarkColor = nullptr;
		FxVar* BarkParams = nullptr;
		FxVar* MossColor = nullptr;
		FxVar* LeafColor = nullptr;
		FxVar* LeafColor2 = nullptr;
		FxVar* LeafParams = nullptr;
		FxVar* ImpostorParams = nullptr;
		FxVar* ViewPos = nullptr;
		FxVar* LeafTex = nullptr;
		FxVar* BarkTex = nullptr;
		FxVar* ImpAlbedo = nullptr;
		FxVar* ImpNormal = nullptr;
		FxVar* FlowerColor = nullptr;
		FxVar* FlowerCenter = nullptr;
		FxVar* BarkPattern = nullptr;
		FxVar* BarkPatternColor = nullptr;
		FxVar* LodRange = nullptr;
		FxVar* LodEye = nullptr;
		FxVar *Photo = nullptr, *PhotoTint = nullptr, *PhotoColor = nullptr, *PhotoNormal = nullptr;
		FxVar *Skin = nullptr, *Proc = nullptr, *BonePose = nullptr;   // Skeletal (차세대 규격)
		FxVar *Crown = nullptr, *CrownMin = nullptr, *CrownDims = nullptr;   // 수관 빛 부피 (Skeletal)
		// 수피 테셀레이션 (Skeletal — 본 · 깊이 프리패스만, 그림자는 그대로): 기법 + 60. Tessellation.fx 의 나눔 값
		FxTechnique* BarkTess = nullptr;
		FxVar *TessViewProj = nullptr, *TessEye = nullptr, *TessParams = nullptr, *TessCull = nullptr;

		void Bind(FxEffect* fx, const char* bark, const char* leaf, const char* impostor, const char* barkTess = nullptr)
		{
			Fx = fx;
			BarkTess = barkTess ? fx->GetTechniqueByName(barkTess) : nullptr;
			TessViewProj = fx->GetVariableByName("gTessViewProj")->AsMatrix();
			TessEye = fx->GetVariableByName("gTessEye")->AsVector();
			TessParams = fx->GetVariableByName("gTessParams")->AsVector();
			TessCull = fx->GetVariableByName("gTessCull")->AsVector();
			Bark = fx->GetTechniqueByName(bark);
			Leaf = fx->GetTechniqueByName(leaf);
			Impostor = fx->GetTechniqueByName(impostor);
			BarkBake = fx->GetTechniqueByName("TreeBarkBakeTech");
			LeafBake = fx->GetTechniqueByName("TreeLeafBakeTech");
			Wind = fx->GetVariableByName("gTreeWind")->AsVector();
			WindParams = fx->GetVariableByName("gTreeWindParams")->AsVector();
			BarkColor = fx->GetVariableByName("gTreeBarkColor")->AsVector();
			BarkParams = fx->GetVariableByName("gTreeBarkParams")->AsVector();
			MossColor = fx->GetVariableByName("gTreeMossColor")->AsVector();
			LeafColor = fx->GetVariableByName("gTreeLeafColor")->AsVector();
			LeafColor2 = fx->GetVariableByName("gTreeLeafColor2")->AsVector();
			LeafParams = fx->GetVariableByName("gTreeLeafParams")->AsVector();
			ImpostorParams = fx->GetVariableByName("gTreeImpostor")->AsVector();
			ViewPos = fx->GetVariableByName("gTreeViewPos")->AsVector();
			LeafTex = fx->GetVariableByName("gTreeLeafTex")->AsShaderResource();
			BarkTex = fx->GetVariableByName("gTreeBarkTex")->AsShaderResource();
			ImpAlbedo = fx->GetVariableByName("gTreeImpostorAlbedo")->AsShaderResource();
			ImpNormal = fx->GetVariableByName("gTreeImpostorNormal")->AsShaderResource();
			FlowerColor = fx->GetVariableByName("gTreeFlowerColor")->AsVector();
			FlowerCenter = fx->GetVariableByName("gTreeFlowerCenter")->AsVector();
			BarkPattern = fx->GetVariableByName("gTreeBarkPattern")->AsVector();
			BarkPatternColor = fx->GetVariableByName("gTreeBarkPatternColor")->AsVector();
			LodRange = fx->GetVariableByName("gTreeLodRange")->AsVector();
			LodEye = fx->GetVariableByName("gTreeLodEye")->AsVector();
			Photo = fx->GetVariableByName("gTreePhoto")->AsVector();
			PhotoTint = fx->GetVariableByName("gTreePhotoTint")->AsVector();
			PhotoColor = fx->GetVariableByName("gTreePhotoColor")->AsShaderResource();
			PhotoNormal = fx->GetVariableByName("gTreePhotoNormal")->AsShaderResource();
			Skin = fx->GetVariableByName("gTreeSkin")->AsVector();
			Proc = fx->GetVariableByName("gTreeProc")->AsVector();
			BonePose = fx->GetVariableByName("gTreeBonePose")->AsShaderResource();
			Crown = fx->GetVariableByName("gTreeCrown")->AsShaderResource();
			CrownMin = fx->GetVariableByName("gTreeCrownMin")->AsVector();
			CrownDims = fx->GetVariableByName("gTreeCrownDims")->AsVector();
		}
		bool Valid() const { return Bark && Bark->IsValid() && Leaf && Leaf->IsValid() && Impostor && Impostor->IsValid(); }
	};

	enum { kMain, kShadow, kNormalDepth };
	TreeVars& Vars(int pass)
	{
		static TreeVars vars[3];
		static bool bound = false;
		if (!bound)
		{
			bound = true;
			vars[kMain].Bind(Effects::InstancedBasicFX->GetFX(), "TreeBarkTech", "TreeLeafTech", "TreeImpostorTech", "TreeBarkTessTech");
			vars[kShadow].Bind(Effects::BuildShadowMapFX->GetFX(), "TreeShadowBarkTech", "TreeShadowLeafTech", "TreeShadowImpostorTech");
			vars[kNormalDepth].Bind(Effects::SsaoNormalDepthFX->GetFX(), "TreeNormalDepthBarkTech", "TreeNormalDepthLeafTech", "TreeNormalDepthImpostorTech", "TreeNormalDepthBarkTessTech");
			if (!vars[kMain].Valid() || !vars[kShadow].Valid() || !vars[kNormalDepth].Valid())
				EditorLog::Write("Tree", "tree techniques missing (main %d, shadow %d, normalDepth %d)", vars[kMain].Valid(), vars[kShadow].Valid(), vars[kNormalDepth].Valid());
		}
		return vars[pass];
	}

	void SetVec(FxVar* v, const XMFLOAT4& f)
	{
		if (v && v->IsValid())
			v->SetFloatVector(&f.x);
	}
	void SetSrv(FxVar* v, GfxShaderResourceView* srv)
	{
		if (v && v->IsValid())
			v->SetResource(srv);
	}
	void SetMatrix(FxEffect* fx, const char* name, CXMMATRIX m)
	{
		if (auto* v = fx->GetVariableByName(name)->AsMatrix(); v && v->IsValid())
			v->SetMatrix(reinterpret_cast<const float*>(&m));
	}

	// ================================================================ 입력 배치 / 인스턴스 버퍼
	struct InstanceData
	{
		XMFLOAT4X4 World;
		XMFLOAT4 Extra;   // x 색 변화, y 바람 위상(0~1), z LOD 섞기 문턱, w 섞기 쪽
	};
	static_assert(sizeof(InstanceData) == 80, "셰이더 TreeInstanceIn 과 같은 배치");

	ComPtr<GfxInputLayout> s_MeshLayout, s_ImpostorLayout;
	ComPtr<GfxBuffer> s_InstanceBuffer;
	UINT s_InstanceCapacity = 0;

	bool EnsureLayouts()
	{
		static bool tried = false;
		if (tried)
			return s_MeshLayout && s_ImpostorLayout;
		tried = true;
		TreeVars& v = Vars(kMain);
		if (!v.Valid())
			return false;
		auto device = Application::GetI()->GetDevice();
		const D3D11_INPUT_ELEMENT_DESC mesh[] = {
			{ "POSITION", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
			{ "NORMAL", 0, DXGI_FORMAT_R32G32B32_FLOAT, 0, 12, D3D11_INPUT_PER_VERTEX_DATA, 0 },
			{ "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0 },
			{ "WIND", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 32, D3D11_INPUT_PER_VERTEX_DATA, 0 },
			{ "AXIS", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 48, D3D11_INPUT_PER_VERTEX_DATA, 0 },
			{ "PHASE", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 64, D3D11_INPUT_PER_VERTEX_DATA, 0 },
			{ "WORLD", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 0, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
			{ "WORLD", 1, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 16, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
			{ "WORLD", 2, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 32, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
			{ "WORLD", 3, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 48, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
			{ "INSTANCE", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 1, 64, D3D11_INPUT_PER_INSTANCE_DATA, 1 },
		};
		D3DX11_PASS_DESC pd;
		v.Bark->GetPassByIndex(0)->GetDesc(&pd);
		HRESULT hr = device->CreateInputLayout(mesh, _countof(mesh), pd.pIAInputSignature, pd.IAInputSignatureSize, s_MeshLayout.GetAddressOf());
		if (FAILED(hr))
			EditorLog::Write("Tree", "mesh input layout failed hr=0x%08X", (unsigned)hr);
		v.Impostor->GetPassByIndex(0)->GetDesc(&pd);
		hr = device->CreateInputLayout(mesh + 6, 5, pd.pIAInputSignature, pd.IAInputSignatureSize, s_ImpostorLayout.GetAddressOf());
		if (FAILED(hr))
			EditorLog::Write("Tree", "impostor input layout failed hr=0x%08X", (unsigned)hr);
		return s_MeshLayout && s_ImpostorLayout;
	}

	GfxBuffer* UploadInstances(GfxContext* dc, const std::vector<InstanceData>& data)
	{
		const UINT count = (UINT)data.size();
		if (count > s_InstanceCapacity)
		{
			s_InstanceCapacity = (std::max)(count, s_InstanceCapacity * 2 + 256);
			D3D11_BUFFER_DESC bd = {};
			bd.Usage = D3D11_USAGE_DYNAMIC;
			bd.ByteWidth = s_InstanceCapacity * sizeof(InstanceData);
			bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
			bd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
			s_InstanceBuffer.Reset();
			Application::GetI()->GetDevice()->CreateBuffer(&bd, nullptr, s_InstanceBuffer.GetAddressOf());
		}
		D3D11_MAPPED_SUBRESOURCE mapped;
		if (!s_InstanceBuffer || FAILED(dc->Map(s_InstanceBuffer.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
			return nullptr;
		memcpy(mapped.pData, data.data(), count * sizeof(InstanceData));
		dc->Unmap(s_InstanceBuffer.Get(), 0);
		return s_InstanceBuffer.Get();
	}

	// ================================================================ 설정 값 (나무 한 종류)
	struct Impostor
	{
		ComPtr<GfxShaderResourceView> Albedo, Normal;
		float FrameSize = 1.0f, CenterY = 0.0f;
		bool Tried = false;
	};
	std::unordered_map<size_t, Impostor> s_Impostors;
	constexpr int kFrames = 8;
	// 프레임 해상도: 화면에서 크게 보이는 큰 나무만 256 (아틀라스 한 장 5.6 MB), 작은 나무 · 덤불은 128 · 64 — 종이 100 여 개라 VRAM
	int FrameResOf(const TreeDesc& d) { return d.Params.Height >= 8.0f ? 256 : (d.Params.Height >= 3.0f ? 128 : 64); }

	// ---- 수피 사진 (텍스처 팩 bark/…): id 마다 색 · 노멀 텍스처 + 평균 색 (종 색으로 물들일 때 나눈다)
	struct BarkPhoto { ComPtr<GfxShaderResourceView> Color, Normal; XMFLOAT3 Mean = { 0.2f, 0.15f, 0.1f }; float Tile = 1.0f; bool Ok = false; };
	float SrgbToLinear(float c) { return c <= 0.04045f ? c / 12.92f : powf((c + 0.055f) / 1.055f, 2.4f); }
	const BarkPhoto* BarkPhotoOf(const std::string& id)
	{
		static std::map<std::string, BarkPhoto> s_Photos;
		auto it = s_Photos.find(id);
		if (it == s_Photos.end())
		{
			BarkPhoto p;
			if (const TextureLibrary::Material* m = TextureLibrary::Find(id))
			{
				auto path = [&](const char* k) { auto mi = m->Maps.find(k); return mi == m->Maps.end() ? std::wstring() : mi->second; };
				if (!path("color").empty() && !path("normal").empty())
				{
					p.Color = ResourceManager::GetI()->LoadTexture(path("color"));
					p.Normal = ResourceManager::GetI()->LoadTexture(path("normal"));
					p.Tile = m->TileMeters;
					// 평균 색 (선형): 64 칸마다 하나
					DirectX::ScratchImage img;
					if (SUCCEEDED(ImageIO::Load(path("color").c_str(), DirectX::WIC_FLAGS_NONE, nullptr, img)) && img.GetImage(0, 0, 0)->format == DXGI_FORMAT_R8G8B8A8_UNORM)
					{
						const DirectX::Image* im = img.GetImage(0, 0, 0);
						double s[3] = { 0, 0, 0 };
						size_t n = 0;
						for (size_t y = 0; y < im->height; y += 8)
							for (size_t x = 0; x < im->width; x += 8, ++n)
								for (int c = 0; c < 3; ++c)
									s[c] += SrgbToLinear(im->pixels[y * im->rowPitch + x * 4 + c] / 255.0f);
						if (n)
							p.Mean = XMFLOAT3((float)(s[0] / n), (float)(s[1] / n), (float)(s[2] / n));
					}
					p.Ok = p.Color && p.Normal;
				}
			}
			it = s_Photos.emplace(id, p).first;
		}
		return it->second.Ok ? &it->second : nullptr;
	}

	// 종 → 수피 사진 id ("" = 쓰지 않음)
	std::string BarkPhotoId(const TreeDesc& d)
	{
		if (d.BarkMaterial == "procedural" || d.Pattern != TreeDesc::BarkPattern::Cracks || d.Params.Shape != TreeParams::Form::Tree)
			return "";
		if (!d.BarkMaterial.empty())
			return d.BarkMaterial;
		const float lum = d.BarkColor.x * 0.3f + d.BarkColor.y * 0.59f + d.BarkColor.z * 0.11f;
		const float sat = (std::max)({ d.BarkColor.x, d.BarkColor.y, d.BarkColor.z }) - (std::min)({ d.BarkColor.x, d.BarkColor.y, d.BarkColor.z });
		if (d.BarkFleck < -0.05f)
			return "bark/smooth-light";   // 자작 (어두운 가로 줄)
		if (d.Params.Leaf == TreeParams::LeafShape::Needle || d.Params.Leaf == TreeParams::LeafShape::Scale)
			return "bark/fir";
		if (d.Moss > 0.55f)
			return "bark/mossy";
		if (d.RidgeDepth < 0.3f)
			return lum > 0.45f ? "bark/smooth-light" : "bark/smooth-dark";
		if (sat < 0.06f && lum > 0.3f)
			return "bark/lichen-grey";
		if (d.RidgeDepth > 1.0f)
			return "bark/oak";
		if (lum < 0.22f)
			return "bark/dark";
		if (lum > 0.4f)
			return "bark/rough-brown";
		return "bark/oak";
	}

	void SetPhotoBark(TreeVars& v, const TreeDesc& d)
	{
		if (!v.Photo || !v.Photo->IsValid())
			return;
		const std::string id = BarkPhotoId(d);
		const BarkPhoto* p = id.empty() ? nullptr : BarkPhotoOf(id);
		if (!p)
		{
			SetVec(v.Photo, XMFLOAT4(0, 0, 0, 0));
			return;
		}
		// 종 색 ÷ 사진 평균 (선형) — 자작은 희게, 소나무는 붉게: 사진 무늬는 그대로, 색만 종에 맞춘다
		const XMFLOAT3 want(SrgbToLinear(d.BarkColor.x), SrgbToLinear(d.BarkColor.y), SrgbToLinear(d.BarkColor.z));
		auto ratio = [](float a, float b) { return std::clamp(a / (std::max)(b, 0.005f), 0.35f, 3.0f); };
		SetVec(v.Photo, XMFLOAT4(1.0f, 1.0f / (std::max)(0.2f, p->Tile), std::clamp(0.6f + d.RidgeDepth * 0.5f, 0.6f, 1.4f), 0.7f));
		SetVec(v.PhotoTint, XMFLOAT4(ratio(want.x, p->Mean.x), ratio(want.y, p->Mean.y), ratio(want.z, p->Mean.z), 1.0f));
		SetSrv(v.PhotoColor, p->Color.Get());
		SetSrv(v.PhotoNormal, p->Normal.Get());
	}

	// ================================================================ 본 바람 (Skeletal — 차세대 식생 규격, 70. TreeWind.fx)
	//  나무 모양 (LOD0 메시 키) 마다 한 묶음: 본 바인드 값 (gBoneRest) + 칸 (나무 한 그루) × 본의 상태 · 자세 (GPU 버퍼).
	//  칸 0 = 지형 · PCG · 칸이 모자란 나무가 같이 쓰는 칸, Tree 컴포넌트는 1 ~ kSkelSlots - 1 (Unreal Dynamic Wind 의 Max Active Instances 처럼)
	constexpr int kSkelSlots = 32;
	float Hash2(float x, float z);

	// 임포스터 (구운 8 방향 사진) 를 쓰는 종인가: 텍스처 없는 Skeletal 은 쓰지 않는다 (먼 표현은 다음 단계 — 굽지 않으니 텍스처 VRAM 0)
	bool HasImpostor(const TreeDesc& d) { return !d.Params.Procedural() && d.BillboardDistance < d.CullDistance; }
	struct SkelGroup
	{
		int BoneCount = 0;
		ComPtr<GfxBuffer> Rest, State, Pose, SlotWind;
		ComPtr<GfxShaderResourceView> RestSrv, PoseSrv, SlotWindSrv;
		ComPtr<GfxUnorderedAccessView> StateUav, PoseUav;
		// 수관 빛 부피 (LOD0 격자 — ByteAddressBuffer, 칸마다 8 바이트)
		ComPtr<GfxBuffer> Crown;
		ComPtr<GfxShaderResourceView> CrownSrv;
		ComPtr<GfxUnorderedAccessView> CrownUav;
		XMFLOAT4 CrownMin = { 0, 0, 0, 0 }, CrownDims = { 0, 0, 0, 0 };
		std::unordered_map<const void*, int> Slots;   // Tree 컴포넌트 → 칸 (주소는 열쇠로만 — 따라가지 않는다)
		XMFLOAT4X4 SlotWorld[kSkelSlots];
		uint32_t SlotSeen[kSkelSlots] = {};
		const TreeDesc* Desc = nullptr;               // 이번 프레임의 바람 값 (같은 모양의 마지막 종)
		uint32_t LastFrame = 0;
		bool Simulated = false;
		bool Failed = false;
	};
	std::map<std::string, SkelGroup> s_Skel;
	uint32_t s_SkelFrame = ~0u;
	float s_SkelTime = -1.0f;
	float s_SkelMs = 0.0f;   // 마지막 시뮬레이션 CPU 기록 시간 (ms, 진단)

	GfxDevice* SkelDevice() { return Application::GetI()->GetDevice(); }

	// GPU 가 쓰는 raw 버퍼 (RWByteAddressBuffer — 엔진의 다른 compute 와 같은 꼴, GL · Vulkan · DX12 로 옮겨진다)
	bool MakeRawBuffer(UINT bytes, const void* init, bool srv, ComPtr<GfxBuffer>& buf, ComPtr<GfxUnorderedAccessView>& uav, ComPtr<GfxShaderResourceView>* srvOut)
	{
		D3D11_BUFFER_DESC d = {};
		d.ByteWidth = (std::max)((bytes + 15u) & ~15u, 16u);
		d.Usage = D3D11_USAGE_DEFAULT;
		d.BindFlags = D3D11_BIND_UNORDERED_ACCESS | (srv ? D3D11_BIND_SHADER_RESOURCE : 0);
		d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
		std::vector<uint8_t> zero;
		if (!init)
		{
			zero.assign(d.ByteWidth, 0);
			init = zero.data();
		}
		D3D11_SUBRESOURCE_DATA sd = { init, 0, 0 };
		if (FAILED(SkelDevice()->CreateBuffer(&d, &sd, buf.GetAddressOf())))
			return false;
		D3D11_UNORDERED_ACCESS_VIEW_DESC u = {};
		u.Format = DXGI_FORMAT_R32_TYPELESS;
		u.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
		u.Buffer.NumElements = d.ByteWidth / 4;
		u.Buffer.Flags = D3D11_BUFFER_UAV_FLAG_RAW;
		if (FAILED(SkelDevice()->CreateUnorderedAccessView(buf.Get(), &u, uav.GetAddressOf())))
			return false;
		if (srvOut)
		{
			D3D11_SHADER_RESOURCE_VIEW_DESC s = {};
			s.Format = DXGI_FORMAT_R32_TYPELESS;
			s.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
			s.BufferEx.NumElements = d.ByteWidth / 4;
			s.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
			if (FAILED(SkelDevice()->CreateShaderResourceView(buf.Get(), &s, srvOut->GetAddressOf())))
				return false;
		}
		return true;
	}

	// float4 구조 버퍼 (StructuredBuffer<float4>): 바인드 값 (고정) · 칸 바람 (프레임마다 CPU 가 쓴다)
	bool MakeFloat4Buffer(UINT count, const void* init, bool dynamic, ComPtr<GfxBuffer>& buf, ComPtr<GfxShaderResourceView>& srv)
	{
		D3D11_BUFFER_DESC d = {};
		d.ByteWidth = (std::max)(count, 1u) * 16u;
		d.Usage = dynamic ? D3D11_USAGE_DYNAMIC : D3D11_USAGE_IMMUTABLE;
		d.BindFlags = D3D11_BIND_SHADER_RESOURCE;
		d.CPUAccessFlags = dynamic ? D3D11_CPU_ACCESS_WRITE : 0;
		d.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_STRUCTURED;
		d.StructureByteStride = 16;
		D3D11_SUBRESOURCE_DATA sd = { init, 0, 0 };
		if (FAILED(SkelDevice()->CreateBuffer(&d, init ? &sd : nullptr, buf.GetAddressOf())))
			return false;
		D3D11_SHADER_RESOURCE_VIEW_DESC s = {};
		s.Format = DXGI_FORMAT_UNKNOWN;
		s.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
		s.Buffer.NumElements = (std::max)(count, 1u);
		return SUCCEEDED(SkelDevice()->CreateShaderResourceView(buf.Get(), &s, srv.GetAddressOf()));
	}

	// 종 (모양) 하나의 묶음 — 처음 쓰일 때 LOD0 의 본으로 버퍼를 만든다. 본 감쇠비: 줄기 · 가지 · 잔가지 순으로 크게 (잎이 공기를 붙잡는다)
	SkelGroup* SkelGroupFor(const TreeDesc& desc)
	{
		if (!desc.Params.Skeletal)
			return nullptr;
		std::string key;
		MakeMeshKey(desc, 0, key);
		SkelGroup& g = s_Skel[key];
		if (g.Failed)
			return nullptr;
		if (g.BoneCount == 0)
		{
			auto mesh = GetMesh(desc, 0);
			if (!mesh || mesh->Bones.empty())
			{
				g.Failed = true;
				return nullptr;
			}
			const int n = (int)mesh->Bones.size();
			static const float kDamping[4] = { 0.08f, 0.12f, 0.15f, 0.2f };
			std::vector<XMFLOAT4> rest((size_t)n * 4);
			for (int i = 0; i < n; ++i)
			{
				const TreeBone& b = mesh->Bones[i];
				const XMFLOAT3 cop(b.CenterOfPressure.x - b.Joint.x, b.CenterOfPressure.y - b.Joint.y, b.CenterOfPressure.z - b.Joint.z);
				const float dx = b.CenterOfMass.x - b.Joint.x, dy = b.CenterOfMass.y - b.Joint.y, dz = b.CenterOfMass.z - b.Joint.z;
				const float inertia = (std::max)(b.Mass * (dx * dx + dy * dy + dz * dz), 1e-5f);   // 관절 둘레 (매단 질량을 질량 중심에 모은 근사)
				rest[i * 4 + 0] = XMFLOAT4(b.Joint.x, b.Joint.y, b.Joint.z, (float)b.Parent);
				rest[i * 4 + 1] = XMFLOAT4(b.Dir.x, b.Dir.y, b.Dir.z, b.MaxBend);
				rest[i * 4 + 2] = XMFLOAT4(cop.x, cop.y, cop.z, inertia);
				rest[i * 4 + 3] = XMFLOAT4(b.DragArea, b.Frequency, kDamping[std::clamp(b.Level, 0, 3)], b.Radius);
			}
			// 자세는 처음에 단위 행렬 (바인드) — 시뮬레이션 전에 그려도 제자리
			std::vector<XMFLOAT4> pose((size_t)kSkelSlots * n * 3);
			for (size_t i = 0; i < (size_t)kSkelSlots * n; ++i)
			{
				pose[i * 3 + 0] = XMFLOAT4(1, 0, 0, 0);
				pose[i * 3 + 1] = XMFLOAT4(0, 1, 0, 0);
				pose[i * 3 + 2] = XMFLOAT4(0, 0, 1, 0);
			}
			const bool ok = MakeFloat4Buffer((UINT)rest.size(), rest.data(), false, g.Rest, g.RestSrv)
				&& MakeRawBuffer((UINT)(kSkelSlots * n * 32), nullptr, false, g.State, g.StateUav, nullptr)
				&& MakeRawBuffer((UINT)(pose.size() * 16), pose.data(), true, g.Pose, g.PoseUav, &g.PoseSrv)
				&& MakeFloat4Buffer(kSkelSlots * 2, nullptr, true, g.SlotWind, g.SlotWindSrv);
			if (!ok)
			{
				EditorLog::Write("Tree", "skeletal wind buffers failed (%d bones)", n);
				g.Failed = true;
				return nullptr;
			}
			for (int s = 0; s < kSkelSlots; ++s)
				XMStoreFloat4x4(&g.SlotWorld[s], XMMatrixIdentity());
			g.BoneCount = n;
			// 수관 빛 부피: 못 만들면 없이 (예전 구 AO 없이 그대로 밝게 — 그리기는 된다)
			if (!mesh->Crown.empty() && MakeRawBuffer((UINT)(mesh->Crown.size() * 2), mesh->Crown.data(), true, g.Crown, g.CrownUav, &g.CrownSrv))
			{
				g.CrownMin = mesh->CrownMin;
				g.CrownDims = mesh->CrownDims;
				g.CrownDims.w = 1.0f;   // 다중 산란 세기
				EditorLog::Write("Tree", "crown light volume: %d x %d x %d cells, %.2f m, leaves see %.0f%% of the sky above, %.0f%% mean transmittance", (int)g.CrownDims.x, (int)g.CrownDims.y, (int)g.CrownDims.z,
					1.0f / g.CrownMin.w, mesh->CrownLeafStats.x * 100.0f, mesh->CrownLeafStats.y * 100.0f);
			}
			float mass = 0.0f, drag = 0.0f;
			if (n > 0)
			{
				mass = mesh->Bones[0].Mass;
				drag = mesh->Bones[0].DragArea;
			}
			EditorLog::Write("Tree", "skeletal wind group: %d bones, tree %.0f kg, drag area %.1f m2, trunk %.2f Hz", n, mass, drag, n > 0 ? mesh->Bones[0].Frequency : 0.0f);
		}
		g.Desc = &desc;
		g.LastFrame = SceneCulling::FrameIndex();
		return &g;
	}

	// 칸: Tree 컴포넌트마다 1 ~ (owner 없음 · 칸이 모자람 = 0, 같이 쓴다). 칸의 월드 = 바람을 물체 공간으로 돌릴 때 · 돌풍 위치
	int SkelSlot(SkelGroup& g, const void* owner, const XMFLOAT4X4& world)
	{
		int slot = 0;
		if (owner)
		{
			auto it = g.Slots.find(owner);
			if (it != g.Slots.end())
				slot = it->second;
			else if ((int)g.Slots.size() < kSkelSlots - 1)
			{
				bool used[kSkelSlots] = {};
				for (const auto& kv : g.Slots)
					used[kv.second] = true;
				for (int s = 1; s < kSkelSlots; ++s)
					if (!used[s])
					{
						slot = s;
						break;
					}
				if (slot > 0)
					g.Slots[owner] = slot;
			}
		}
		const uint32_t frame = SceneCulling::FrameIndex();
		if (slot > 0 || g.SlotSeen[0] != frame)   // 칸 0 은 그 프레임의 첫 나무 자리로
			g.SlotWorld[slot] = world;
		g.SlotSeen[slot] = frame;
		return slot;
	}

	// 프레임마다 한 번 (첫 DrawAll 의 나무 목록 뒤): 쓰인 묶음마다 칸 바람을 올리고 SimulateCS → PoseCS
	void SimulateSkeletal(GfxContext* dc)
	{
		const uint32_t frame = SceneCulling::FrameIndex();
		if (frame == s_SkelFrame)
			return;
		s_SkelFrame = frame;
		const float dt = s_SkelTime < 0.0f ? 1.0f / 60.0f : std::clamp(s_Time - s_SkelTime, 0.0f, 1.0f / 30.0f);
		s_SkelTime = s_Time;
		if (s_Skel.empty())
			return;
		static ComPtr<FxEffect> s_Fx;
		static bool s_FxFailed = false;
		if (!s_Fx && !s_FxFailed)
		{
			std::string error;
			s_Fx = FxEffect::Load(L"../Shaders/70. TreeWind.fx", error);
			if (!s_Fx)
			{
				s_FxFailed = true;
				EditorLog::Write("Tree", "70. TreeWind.fx failed to load: %s", error.c_str());
			}
		}
		if (!s_Fx)
			return;
		FxTechnique* simTech = s_Fx->GetTechniqueByName("TreeWindSimulateTech");
		FxTechnique* poseTech = s_Fx->GetTechniqueByName("TreeWindPoseTech");
		if (!simTech || !simTech->IsValid() || !poseTech || !poseTech->IsValid())
			return;
		auto var = [](const char* name) { FxVar* v = s_Fx->GetVariableByName(name); return v && v->IsValid() ? v : nullptr; };
		FxVar *vRest = var("gBoneRest"), *vSlot = var("gSlotWind"), *vState = var("gBoneState"), *vPose = var("gBonePose");
		FxVar *vCount = var("gBoneCount"), *vSlots = var("gSlotCount"), *vDt = var("gDt"), *vTime = var("gTime"), *vTune = var("gWindTune");
		const auto t0 = std::chrono::steady_clock::now();
		PROFILE_GPU("Trees.Wind");
		// 지난 프레임 그리기가 자세 버퍼를 정점 셰이더 입력 (SRV) 으로 묶어 둔 채일 수 있다 — UAV 로 쓰기 전에 푼다 (다음 그리기가 효과 Apply 로 다시 묶는다)
		{
			GfxShaderResourceView* none[32] = {};
			dc->VSSetShaderResources(0, 32, none);
		}
		const float weather = (std::max)(0.0f, WeatherState::Get().WindStrength);
		for (auto& [key, g] : s_Skel)
		{
			if (g.BoneCount == 0 || !g.Desc || frame - g.LastFrame > 1u)
				continue;
			// 300 프레임 안 보인 칸은 놓는다 (지운 Tree 컴포넌트)
			for (auto it = g.Slots.begin(); it != g.Slots.end();)
				it = frame - g.SlotSeen[it->second] > 300u ? g.Slots.erase(it) : std::next(it);
			int slotCount = 1;
			for (const auto& kv : g.Slots)
				slotCount = (std::max)(slotCount, kv.second + 1);
			// 칸 바람: 월드 바람 (방향 · 풍속 × 날씨 돌풍 배율) 을 칸의 물체 공간으로 (회전만)
			const TreeDesc& d = *g.Desc;
			const float yaw = XMConvertToRadians(d.WindDirection);
			const XMVECTOR windW = XMVectorScale(XMVectorSet(sinf(yaw), 0.0f, cosf(yaw), 0.0f), (std::max)(0.0f, d.WindSpeed) * weather);
			D3D11_MAPPED_SUBRESOURCE mapped;
			if (FAILED(dc->Map(g.SlotWind.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
				continue;
			XMFLOAT4* out = static_cast<XMFLOAT4*>(mapped.pData);
			for (int s = 0; s < kSkelSlots; ++s)
			{
				const XMMATRIX w = XMLoadFloat4x4(&g.SlotWorld[s]);
				XMMATRIX rot = w;
				rot.r[0] = XMVector3Normalize(w.r[0]);
				rot.r[1] = XMVector3Normalize(w.r[1]);
				rot.r[2] = XMVector3Normalize(w.r[2]);
				rot.r[3] = XMVectorSet(0, 0, 0, 1);
				XMFLOAT3 local;
				XMStoreFloat3(&local, XMVector3TransformNormal(windW, XMMatrixTranspose(rot)));
				const XMFLOAT4X4& m = g.SlotWorld[s];
				out[s * 2 + 0] = XMFLOAT4(local.x, local.y, local.z, Hash2(m._41, m._43) * 6.2831853f);
				out[s * 2 + 1] = XMFLOAT4(m._41, m._43, 0.0f, 0.0f);
			}
			dc->Unmap(g.SlotWind.Get(), 0);

			const uint32_t boneCount = (uint32_t)g.BoneCount, slots = (uint32_t)slotCount;
			if (vCount) vCount->SetRawValue(&boneCount, 0, 4);
			if (vSlots) vSlots->SetRawValue(&slots, 0, 4);
			if (vDt) vDt->SetRawValue(&dt, 0, 4);
			if (vTime) vTime->SetRawValue(&s_Time, 0, 4);
			const XMFLOAT4 tune((std::max)(0.0f, d.WindResponse), (std::max)(0.05f, d.Stiffness), std::clamp(d.Gust, 0.0f, 1.0f), 1.0f);
			if (vTune) vTune->SetFloatVector(&tune.x);
			const UINT groups = (boneCount * slots + 63u) / 64u;
			auto run = [&](FxTechnique* tech, bool pose) {
				if (vRest) vRest->SetResource(g.RestSrv.Get());
				if (vSlot) vSlot->SetResource(g.SlotWindSrv.Get());
				if (vState) vState->SetUnorderedAccessView(g.StateUav.Get());
				if (vPose) vPose->SetUnorderedAccessView(pose ? g.PoseUav.Get() : nullptr);
				tech->GetPassByIndex(0)->Apply(0, dc);
				dc->Dispatch(groups, 1, 1);
				if (vRest) vRest->SetResource(nullptr);
				if (vSlot) vSlot->SetResource(nullptr);
				if (vState) vState->SetUnorderedAccessView(nullptr);
				if (vPose) vPose->SetUnorderedAccessView(nullptr);
				GfxShaderResourceView* ns[4] = {};
				GfxUnorderedAccessView* nu[4] = {};
				dc->CSSetShaderResources(0, 4, ns);
				dc->CSSetUnorderedAccessViews(0, 4, nu, nullptr);
			};
			run(simTech, false);
			run(poseTech, true);
			g.Simulated = true;
		}
		s_SkelMs = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count();
	}

	// posed = false: 바인드 자세 (임포스터 굽기 — 바람 0)
	void SetLook(TreeVars& v, const TreeDesc& d, const Impostor* imp, float windScale, bool posed = true)
	{
		// Skeletal (차세대 규격): 수피 · 잎이 식 — 사진 · 구운 텍스처를 만들지도 묶지도 않는다 (텍스처 VRAM 0)
		const bool skel = d.Params.Skeletal;
		const bool proc = d.Params.Procedural();   // 텍스처 없는 표면 (Skeletal · 땅 식물의 ProcSurface)
		SkelGroup* sg = skel ? SkelGroupFor(d) : nullptr;
		// x 식, y 수피 꼴 (TreeDesc::ProcBark), z 잎 꼴 (TreeParams::ProcLeaf), w 소나무 주황 껍질이 시작하는 높이 (m — 줄기의 45 %)
		SetVec(v.Proc, XMFLOAT4(proc ? 1.0f : 0.0f, (float)(int)d.BarkStyle, (float)(int)d.Params.LeafStyle, d.Params.Height * 0.45f));
		// y > 0 이면 정점 Wind 가 본 번호 — 묶음을 못 만들었어도 바인드 자세로 (예전 바람 식에 본 번호가 들어가지 않게)
		SetVec(v.Skin, XMFLOAT4(sg && sg->Simulated && posed ? 1.0f : 0.0f, skel ? (float)(std::max)(1, sg ? sg->BoneCount : 1) : 0.0f,
			d.LeafFlutter, posed ? (std::max)(0.0f, d.WindSpeed * windScale) : 0.0f));
		SetSrv(v.BonePose, sg && sg->Simulated ? sg->PoseSrv.Get() : nullptr);
		// 수관 빛 부피 (w = 0 이면 셰이더가 읽지 않는다)
		const bool crown = sg && sg->CrownSrv && d.CrownLight > 0.0f;
		SetVec(v.CrownMin, crown ? sg->CrownMin : XMFLOAT4(0, 0, 0, 0));
		SetVec(v.CrownDims, crown ? XMFLOAT4(sg->CrownDims.x, sg->CrownDims.y, sg->CrownDims.z, d.CrownLight) : XMFLOAT4(1, 1, 1, 0));
		SetSrv(v.Crown, crown ? sg->CrownSrv.Get() : nullptr);
		if (proc)
			SetVec(v.Photo, XMFLOAT4(0, 0, 0, 0));
		else
			SetPhotoBark(v, d);
		const float yaw = XMConvertToRadians(d.WindDirection);
		const float strength = std::clamp(d.WindStrength, 0.0f, 2.0f) * windScale;
		const float h = (std::max)(d.Params.Height, 0.1f);
		SetVec(v.Wind, XMFLOAT4(sinf(yaw) * strength, 0.0f, cosf(yaw) * strength, s_Time));
		SetVec(v.WindParams, XMFLOAT4(d.TrunkSway * h / 9.0f, d.BranchSway * std::clamp(h / 9.0f, 0.2f, 1.5f), d.LeafFlutter, 0.0f));
		SetVec(v.BarkColor, XMFLOAT4(d.BarkColor.x, d.BarkColor.y, d.BarkColor.z, d.Moss));
		SetVec(v.BarkParams, XMFLOAT4(d.RidgeDepth * 0.04f, d.RidgeFrequency, d.BarkSmoothness, d.BarkFleck));
		SetVec(v.MossColor, d.MossColor);
		SetVec(v.LeafColor, XMFLOAT4(d.LeafColor.x, d.LeafColor.y, d.LeafColor.z, d.LeafVariation));
		SetVec(v.LeafColor2, XMFLOAT4(d.LeafColor2.x, d.LeafColor2.y, d.LeafColor2.z, (float)(int)d.Params.Leaf));
		SetVec(v.LeafParams, XMFLOAT4(d.LeafTransmission, d.LeafSmoothness, (float)std::clamp(d.Params.LeavesPerCard, 1, 16), d.LeafLength));
		SetSrv(v.LeafTex, proc ? nullptr : TreeTextures::Leaf((int)d.Params.Leaf, d.Params.LeavesPerCard, d.LeafLength, d.Params.FlowerPetals));
		// a = 꽃잎 수 (0 = 꽃 없음 — 셰이더 TreeIsFlower 는 0.5 넘으면 꽃, 텍스처 없는 꽃은 이 수만큼 꽃잎)
		SetVec(v.FlowerColor, XMFLOAT4(d.FlowerColor.x, d.FlowerColor.y, d.FlowerColor.z, (float)(std::max)(0, d.Params.FlowerPetals)));
		SetVec(v.FlowerCenter, d.FlowerCenter);
		SetVec(v.BarkPattern, XMFLOAT4((float)(int)d.Pattern, (std::max)(d.PatternSpacing, 0.01f), d.PatternDepth, 0.0f));
		SetVec(v.BarkPatternColor, proc ? d.BarkAccent : d.PatternColor);   // 텍스처 없는 수피: 무늬 색 (자작 껍질눈 · 소나무 주황)
		SetSrv(v.BarkTex, proc ? nullptr : TreeTextures::Bark());
		if (imp)
		{
			SetVec(v.ImpostorParams, XMFLOAT4((float)kFrames, imp->FrameSize, imp->CenterY, 0.35f));
			SetSrv(v.ImpAlbedo, imp->Albedo.Get());
			SetSrv(v.ImpNormal, imp->Normal.Get());
		}
	}

	// ================================================================ 임포스터 굽기
	//  LOD0 을 물체 공간(단위 행렬, 바람 0)에서 8 방향 정사영으로 알베도·법선 아틀라스(가로 8 칸)에 그린다
	bool BakeImpostor(Impostor& imp, const TreeDesc& desc)
	{
		imp.Tried = true;
		auto mesh = GetMesh(desc, 0);
		TreeVars& v = Vars(kMain);
		if (!mesh || !mesh->VB || !v.BarkBake || !v.BarkBake->IsValid() || !EnsureLayouts())
			return false;
		const auto t0 = std::chrono::steady_clock::now();
		auto device = Application::GetI()->GetDevice();
		GfxContext* dc = Application::GetI()->GetDeviceContext();
		const int kFrameRes = FrameResOf(desc);
		const UINT W = kFrames * kFrameRes, H = kFrameRes;

		ComPtr<GfxTexture2D> tex[2], depth;
		ComPtr<GfxRenderTargetView> rtv[2];
		ComPtr<GfxDepthStencilView> dsv;
		D3D11_TEXTURE2D_DESC td = {};
		td.Width = W; td.Height = H; td.MipLevels = kFrameRes >= 256 ? 6 : (kFrameRes >= 128 ? 5 : 4); td.ArraySize = 1;
		td.Format = DXGI_FORMAT_R8G8B8A8_UNORM; td.SampleDesc.Count = 1; td.Usage = D3D11_USAGE_DEFAULT;
		td.BindFlags = D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE;
		td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;
		for (int i = 0; i < 2; ++i)
		{
			if (FAILED(device->CreateTexture2D(&td, nullptr, tex[i].GetAddressOf())))
				return false;
			device->CreateRenderTargetView(tex[i].Get(), nullptr, rtv[i].GetAddressOf());
		}
		ComPtr<GfxShaderResourceView> srv[2];
		for (int i = 0; i < 2; ++i)
			device->CreateShaderResourceView(tex[i].Get(), nullptr, srv[i].GetAddressOf());
		td.MipLevels = 1; td.MiscFlags = 0; td.Format = DXGI_FORMAT_D24_UNORM_S8_UINT; td.BindFlags = D3D11_BIND_DEPTH_STENCIL;
		if (FAILED(device->CreateTexture2D(&td, nullptr, depth.GetAddressOf())))
			return false;
		device->CreateDepthStencilView(depth.Get(), nullptr, dsv.GetAddressOf());

		// 지금 상태 보관
		ComPtr<GfxRenderTargetView> oldRtv[2];
		ComPtr<GfxDepthStencilView> oldDsv;
		dc->OMGetRenderTargets(2, oldRtv[0].GetAddressOf(), oldDsv.GetAddressOf());
		UINT vpCount = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
		D3D11_VIEWPORT oldVp[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
		dc->RSGetViewports(&vpCount, oldVp);
		ComPtr<GfxBlendState> oldBlend; float oldFactor[4]; UINT oldMask = 0;
		dc->OMGetBlendState(oldBlend.GetAddressOf(), oldFactor, &oldMask);
		ComPtr<GfxDepthStencilState> oldDss; UINT oldRef = 0;
		dc->OMGetDepthStencilState(oldDss.GetAddressOf(), &oldRef);
		ComPtr<GfxRasterizerState> oldRs;
		dc->RSGetState(oldRs.GetAddressOf());

		GfxRenderTargetView* targets[2] = { rtv[0].Get(), rtv[1].Get() };
		dc->OMSetRenderTargets(2, targets, dsv.Get());
		// 빈 곳: 잎 색(알파 0)으로 지워 밉에서 가장자리가 검게 번지지 않게, 법선은 위
		const float clearAlbedo[4] = { desc.LeafColor.x, desc.LeafColor.y, desc.LeafColor.z, 0.0f };
		const float clearNormal[4] = { 0.5f, 1.0f, 0.5f, 1.0f };
		dc->ClearRenderTargetView(rtv[0].Get(), clearAlbedo);
		dc->ClearRenderTargetView(rtv[1].Get(), clearNormal);
		dc->ClearDepthStencilView(dsv.Get(), D3D11_CLEAR_DEPTH, 1.0f, 0);
		dc->OMSetBlendState(nullptr, nullptr, 0xffffffff);

		// 프레임 크기: 줄기 축에서 가장 먼 가로 거리와 높이 중 큰 쪽
		const Vec3 mn = mesh->BoundsMin, mx = mesh->BoundsMax;
		const float radius = (std::max)((std::max)(fabsf(mn.x), fabsf(mx.x)), (std::max)(fabsf(mn.z), fabsf(mx.z)));
		const float size = (std::max)(radius * 2.0f, mx.y - mn.y) * 1.06f;
		const float cy = (mn.y + mx.y) * 0.5f;

		SetLook(v, desc, nullptr, 0.0f, false);   // 바람 0 (Skeletal 은 바인드 자세)
		std::vector<InstanceData> one(1);
		XMStoreFloat4x4(&one[0].World, XMMatrixIdentity());
		one[0].Extra = XMFLOAT4(0.5f, 0.0f, 0.0f, 0.0f);
		GfxBuffer* inst = UploadInstances(dc, one);
		const UINT strides[2] = { sizeof(TreeVertex), sizeof(InstanceData) }, offsets[2] = { 0, 0 };
		GfxBuffer* vbs[2] = { mesh->VB.Get(), inst };
		dc->IASetInputLayout(s_MeshLayout.Get());
		dc->IASetVertexBuffers(0, 2, vbs, strides, offsets);
		dc->IASetIndexBuffer(mesh->IB.Get(), DXGI_FORMAT_R32_UINT, 0);
		dc->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
		const float dist = size * 2.0f;
		for (int k = 0; k < kFrames; ++k)
		{
			const D3D11_VIEWPORT vp = { (float)(k * kFrameRes), 0.0f, (float)kFrameRes, (float)kFrameRes, 0.0f, 1.0f };
			dc->RSSetViewports(1, &vp);
			const float a = XM_2PI * k / kFrames;   // 0 = 물체 +Z 쪽에서 봄 (셰이더 TreeImpostorVertex 와 같음)
			const XMVECTOR eye = XMVectorSet(sinf(a) * dist, cy, cosf(a) * dist, 1.0f);
			const XMMATRIX view = XMMatrixLookAtLH(eye, XMVectorSet(0, cy, 0, 1), XMVectorSet(0, 1, 0, 0));
			const XMMATRIX proj = XMMatrixOrthographicLH(size, size, 0.01f, dist * 2.0f + size);
			Effects::InstancedBasicFX->SetViewProj(view * proj);
			if (mesh->BarkIndexCount > 0)
			{
				v.BarkBake->GetPassByIndex(0)->Apply(0, dc);
				dc->DrawIndexedInstanced(mesh->BarkIndexCount, 1, 0, 0, 0);
			}
			if (mesh->LeafIndexCount > 0)
			{
				v.LeafBake->GetPassByIndex(0)->Apply(0, dc);
				dc->DrawIndexedInstanced(mesh->LeafIndexCount, 1, mesh->BarkIndexCount, 0, 0);
			}
		}

		// 되돌리기
		GfxRenderTargetView* restore[2] = { oldRtv[0].Get(), oldRtv[1].Get() };
		dc->OMSetRenderTargets(2, restore, oldDsv.Get());
		if (vpCount > 0)
			dc->RSSetViewports(vpCount, oldVp);
		dc->OMSetBlendState(oldBlend.Get(), oldFactor, oldMask);
		dc->OMSetDepthStencilState(oldDss.Get(), oldRef);
		dc->RSSetState(oldRs.Get());
		dc->GenerateMips(srv[0].Get());
		dc->GenerateMips(srv[1].Get());

		imp.Albedo = srv[0];
		imp.Normal = srv[1];
		imp.FrameSize = size;
		imp.CenterY = cy;
		const float ms = std::chrono::duration<float, std::milli>(std::chrono::steady_clock::now() - t0).count();
		EditorLog::Write("Tree", "impostor baked seed %d: %d frames %u x %u, frame %.1f m (%.1f ms)", desc.Params.Seed, kFrames, W, H, size, ms);
		return true;
	}

	Impostor* GetImpostor(const TreeDesc& desc, bool bake)
	{
		Impostor& imp = s_Impostors[desc.ImpostorKey ? desc.ImpostorKey : desc.Hash()];
		if (!imp.Tried && bake)
			BakeImpostor(imp, desc);
		return imp.Albedo ? &imp : nullptr;
	}

	// ================================================================ 모으기
	// 셀째 그리는 묶음 한 칸: 인스턴스 버퍼 + 이 단계의 거리 범위 (정점 셰이더가 인스턴스마다 고른다)
	struct CellSegment
	{
		GfxBuffer* Buffer = nullptr;
		uint32_t Count = 0;
		uint64_t Serial = 0;                // 셀 버퍼 번호 (합친 버퍼의 서명 — 주소는 다시 쓰일 수 있어 번호로)
		XMFLOAT4 Range = { 0, 0, 0, 0 };   // x 가까운 끝, y 먼 끝, z · w 섞는 띠 (gTreeLodRange)
	};

	// 종 · 단계 · 패스마다 셀 버퍼들을 큰 버퍼 하나로 (GPU 복사) → 그리기 한 번. 담은 셀이 그대로면 (서명) 다시 복사하지 않는다 —
	//  셀마다 그리면 숲 · 풀 화면에서 그리기 호출이 프레임에 1 만 번을 넘었다 (CPU 30 ~ 50 ms)
	struct MergedCells
	{
		ComPtr<GfxBuffer> Buffer;
		uint32_t Capacity = 0;
		uint64_t Filled = 0;
		uint32_t LastUsed = 0;
	};
	std::unordered_map<uint64_t, MergedCells> s_MergedCells;
	uint64_t s_CellSerial = 0;

	struct Batch
	{
		const TreeDesc* Desc = nullptr;
		std::vector<InstanceData> Lists[3];   // LOD0, LOD1, 임포스터
		std::vector<XMFLOAT4> Spheres[3];      // 같은 순서의 경계 구 (오클루전 컬링 — 본 패스에서 GPU 가 거른다)
		std::vector<CellSegment> CellLists[3]; // 셀째 (LOD0, LOD1, 임포스터)
		bool Used = false;
	};
	std::unordered_map<size_t, Batch> s_Batches;

	// 화면 하나 동안 쓰는 나무 목록 (BeginView 뒤 첫 DrawAll 이 만든다): 패스·그림자 조각마다 다시 훑지 않게
	// 경계 구, 카메라 거리(크기 배율로 나눈 값)를 미리 구해 둔다. 거리상 안 그리는 나무는 넣지 않는다
	struct TreeRecord
	{
		Batch* B;
		XMFLOAT4X4 World;
		Vec3 Center;
		float Radius;
		float Dist;
		float Tint, Phase;
		bool CastShadows;
		uint32 LayerBit;   // 그 GameObject (Tree 또는 지형) 의 레이어 — Culling Mask
	};
	std::vector<TreeRecord> s_Records;

	// 셀째 그리는 바깥 셀 (화면 하나 동안) — 버퍼는 shared_ptr 로 잡아 둔다 (그리는 동안 셀이 버려져도)
	struct CellRecord
	{
		Batch* B = nullptr;
		std::shared_ptr<TreeRenderer::CellBuffer> Instances;
		uint32_t Count = 0;
		Vec3 Min, Max;            // 식물 크기만큼 넓힌 범위
		float MinScale = 1.0f, MaxScale = 1.0f;
		float Radius = 1.0f;      // 식물 경계 구 반지름 (배율 1)
		bool CastShadows = true;
		float ShadowDistance = 1e9f;
	};
	std::vector<CellRecord> s_CellRecords;

	// 바깥 셀 목록 캐시 (화면 종류마다 — Game · Scene 뷰). 셀 수천 x 종을 프레임마다 모으면 Release 6 ms 였다.
	//  카메라가 kCellCacheMove 넘게 움직이거나 kCellCacheFrames 프레임 지나거나 셀이 바뀌면 (MarkExternalCellsDirty) 다시 모은다.
	//  가까운 큰 나무 (인스턴스마다 기록) 도 같이 보관 — 기록은 행렬을 복사하고 셀 버퍼는 shared_ptr 라 셀이 버려져도 안전
	constexpr float kCellCacheMove = 2.0f;
	constexpr uint32_t kCellCacheFrames = 20;
	struct CellCache
	{
		bool Valid = false, Dirty = true;
		Vec3 Eye;
		uint32_t Frame = 0;
		std::vector<CellRecord> Cells;
		std::vector<TreeRecord> Near;
	};
	CellCache s_CellCache[2];
	const std::vector<CellRecord>* s_ActiveCells = &s_CellRecords;

	float NearDistance(const Vec3& p, const Vec3& mn, const Vec3& mx)
	{
		const float dx = (std::max)({ mn.x - p.x, 0.0f, p.x - mx.x });
		const float dy = (std::max)({ mn.y - p.y, 0.0f, p.y - mx.y });
		const float dz = (std::max)({ mn.z - p.z, 0.0f, p.z - mx.z });
		return sqrtf(dx * dx + dy * dy + dz * dz);
	}
	float FarDistance(const Vec3& p, const Vec3& mn, const Vec3& mx)
	{
		const float dx = (std::max)(fabsf(p.x - mn.x), fabsf(p.x - mx.x));
		const float dy = (std::max)(fabsf(p.y - mn.y), fabsf(p.y - mx.y));
		const float dz = (std::max)(fabsf(p.z - mn.z), fabsf(p.z - mx.z));
		return sqrtf(dx * dx + dy * dy + dz * dz);
	}

	// 단계마다 거리 범위 (gTreeLodRange). CPU 경로 (인스턴스마다 디더) 와 같은 경계 · 띠: LOD0 ~ LodDistance ~ LOD1 ~ Billboard ~ 임포스터 ~ Cull (끝 5 % 에서 사라짐).
	//  임포스터가 없는 종 (Billboard ≥ Cull) 은 LOD1 이 끝까지. 그림자 (discrete) 는 띠 없이
	bool LodRangeOf(const TreeDesc& d, int lod, bool discrete, XMFLOAT4& out)
	{
		const float l1 = d.LodDistance, l2 = d.BillboardDistance, lc = d.CullDistance;
		const bool imp = HasImpostor(d);
		const float b1 = l1 * 0.1f, b2 = l2 * 0.1f, bc = lc * 0.05f;
		if (discrete)
		{
			if (lod == 0) out = { 0.0f, l1, 0, 0 };
			else if (lod == 1) out = { l1, imp ? l2 : lc, 0, 0 };
			else if (imp) out = { l2, lc, 0, 0 };
			else return false;
			return true;
		}
		if (lod == 0) out = { 0.0f, l1, 0.0f, b1 };
		else if (lod == 1) out = imp ? XMFLOAT4(l1, l2, b1, b2) : XMFLOAT4(l1, lc - bc * 0.5f, b1, bc);
		else if (imp) out = { l2, lc - bc * 0.5f, b2, bc };
		else return false;
		return true;
	}
	uint32 s_RecordLayer = 0xFFFFFFFFu;
	bool s_RecordsValid = false;
	bool s_RecordsEditor = false;
	uint32_t s_RecordsFrame = 0;
	// 깊이 사전 패스의 LOD 목록을 같은 화면의 본 패스가 그대로 쓴다 (같은 카메라 → 같은 절두체·LOD)
	uint32_t s_ViewSerial = 0;
	uint32_t s_ListsSerial = ~0u;
	int s_ListsPass = -1;
	bool s_ListsEditor = false;
	int s_ListsTrees = 0;

	// 지형 나무의 월드 행렬 캐시 (높이·나무·위치가 바뀔 때만 다시)
	struct TerrainCache
	{
		unsigned HeightRev = ~0u, TreeRev = ~0u;
		Vec3 Origin = Vec3(1e30f, 0, 0);
		std::vector<XMFLOAT4X4> Worlds;
	};
	std::unordered_map<const TerrainData*, TerrainCache> s_TerrainCache;

	const TerrainCache& TerrainWorlds(const TerrainData& data, const Vec3& origin)
	{
		TerrainCache& c = s_TerrainCache[&data];
		if (c.HeightRev == data.Revision && c.TreeRev == data.TreeRevision && (c.Origin - origin).LengthSquared() < 1e-8f)
			return c;
		c.HeightRev = data.Revision;
		c.TreeRev = data.TreeRevision;
		c.Origin = origin;
		c.Worlds.resize(data.TreeInstances.size());
		for (size_t i = 0; i < data.TreeInstances.size(); ++i)
		{
			const TerrainTreeInstance& t = data.TreeInstances[i];
			const float lx = t.X * data.Size.x, lz = t.Z * data.Size.z;
			const float y = data.GetHeight(lx, lz);
			const XMMATRIX w = XMMatrixScaling(t.WidthScale, t.HeightScale, t.WidthScale) * XMMatrixRotationY(t.Rotation)
				* XMMatrixTranslation(origin.x + lx, origin.y + y, origin.z + lz);
			XMStoreFloat4x4(&c.Worlds[i], w);
		}
		return c;
	}

	// 메시 데이터 (LOD 0 · 1) 를 백그라운드 잡에서 — 이미 있거나 만드는 중이면 건너뛴다
	void PrewarmMeshAsync(const TreeDesc& desc)
	{
		if (!desc.Params.Procedural())   // 잎 아틀라스도 (첫 그리기에 구웠다) — 텍스처 없는 종은 없다
			TreeTextures::PrewarmLeafAsync((int)desc.Params.Leaf, desc.Params.LeavesPerCard, desc.LeafLength, desc.Params.FlowerPetals);
		for (int lod = 0; lod < 2; ++lod)
		{
			std::string key;
			MakeMeshKey(desc, lod, key);
			if (s_Meshes.count(key))
				continue;
			{
				std::lock_guard<std::mutex> guard(s_PreLock);
				if (s_Pregenerated.count(key) || !s_PrePending.insert(key).second)
					continue;
			}
			TreeParams params = desc.Params;
			params.LeafLengthForHull = desc.Params.Procedural() ? -1.0f : desc.LeafLength;
			SceneStreaming::QueuePrewarmJob([params, lod, key]() {
				auto data = std::make_shared<TreeMeshData>();
				TreeGenerator::Generate(params, *data, lod);
				std::lock_guard<std::mutex> guard(s_PreLock);
				s_Pregenerated[key] = std::move(data);
				s_PrePending.erase(key);
			});
		}
	}

	// 씬 스트리밍: 메인 GPU 미리 데우기를 나무 종류마다 한 번 (같은 종류의 Tree 가 수백 개여도)
	void QueueGpuPrewarm(const TreeDesc& desc)
	{
		static std::unordered_set<size_t> s_Queued;
		if (SceneStreaming::MainPrewarmPending() == 0)
			s_Queued.clear();   // 지난 불러오기의 줄은 끝났다 (캐시에서 버려졌을 수 있어 다시 건다)
		if (!s_Queued.insert(desc.Hash()).second)
			return;
		const TreeDesc* d = &desc;   // 미리 지은 씬의 컴포넌트 · 지형 데이터 — 바꿔 끼우기 전에 쓴다 (취소하면 줄을 버린다)
		SceneStreaming::QueueMainPrewarm([d]() { TreeRenderer::PrewarmGpu(*d); });
	}

	void PrewarmTerrainImpl(const TerrainData& data, const Vec3& origin)
	{
		for (const TreeDesc& d : data.TreePrototypes)
		{
			PrewarmMeshAsync(d);
			QueueGpuPrewarm(d);
		}
		if (!data.TreeInstances.empty())
			TerrainWorlds(data, origin);
	}

	// 절두체 평면 (행 벡터 × 행렬 규약). planes 수 = 6 (그림자는 가까운 면 없이 5)
	void ExtractPlanes(CXMMATRIX m, XMFLOAT4 planes[6])
	{
		XMFLOAT4X4 f;
		XMStoreFloat4x4(&f, m);
		auto col = [&](int c) { return XMVectorSet(f.m[0][c], f.m[1][c], f.m[2][c], f.m[3][c]); };
		const XMVECTOR c0 = col(0), c1 = col(1), c2 = col(2), c3 = col(3);
		const XMVECTOR p[6] = { c3 + c0, c3 - c0, c3 + c1, c3 - c1, c3 - c2, c2 };
		for (int i = 0; i < 6; ++i)
		{
			const XMVECTOR n = XMPlaneNormalize(p[i]);
			XMStoreFloat4(&planes[i], n);
		}
	}

	float Hash2(float x, float z)
	{
		const float h = sinf(x * 12.9898f + z * 78.233f) * 43758.5453f;
		return h - floorf(h);
	}
}

namespace TreeRenderer
{
	void UpdateTime()
	{
		static const auto start = std::chrono::steady_clock::now();
		s_Time = std::chrono::duration<float>(std::chrono::steady_clock::now() - start).count();
	}

	const Stats& LastStats(bool editor) { return s_Stats[editor ? 1 : 0]; }

	void CollectMemory(std::vector<MemoryStats::Item>& gpu, std::vector<MemoryStats::Item>& cpu)
	{
		for (const auto& [key, mesh] : s_Meshes)
		{
			if (!mesh)
				continue;
			const std::string name = "Tree mesh " + std::to_string(std::hash<std::string>()(key) % 100000) + (key.find("#1") != std::string::npos ? " (LOD1)" : " (LOD0)");
			gpu.push_back({ name, MemoryStats::ResourceBytes(mesh->VB.Get()) + MemoryStats::ResourceBytes(mesh->IB.Get()) });
			cpu.push_back({ name + " pick data", mesh->Positions.capacity() * sizeof(XMFLOAT3) + mesh->Indices.capacity() * sizeof(uint32_t) });
		}
		for (const auto& [key, imp] : s_Impostors)
			if (imp.Albedo)
				gpu.push_back({ "Impostor " + std::to_string(key % 100000), MemoryStats::ViewBytes(imp.Albedo.Get()) + MemoryStats::ViewBytes(imp.Normal.Get()) });
		for (const auto& [key, g] : s_Skel)
			if (g.BoneCount > 0)
				gpu.push_back({ "Tree wind bones " + std::to_string(std::hash<std::string>()(key) % 100000) + " (" + std::to_string(g.BoneCount) + " bones)",
					MemoryStats::ResourceBytes(g.Rest.Get()) + MemoryStats::ResourceBytes(g.State.Get()) + MemoryStats::ResourceBytes(g.Pose.Get()) + MemoryStats::ResourceBytes(g.SlotWind.Get())
						+ MemoryStats::ResourceBytes(g.Crown.Get()) });
		TreeTextures::CollectMemory(gpu);
	}

	void BeginView()
	{
		s_RecordsValid = false;
		++s_ViewSerial;
		// 300 프레임 안 쓴 합친 셀 버퍼는 놓는다 (카메라가 지나간 곳)
		const uint32_t frame = SceneCulling::FrameIndex();
		for (auto it = s_MergedCells.begin(); it != s_MergedCells.end();)
			it = frame - it->second.LastUsed > 300u ? s_MergedCells.erase(it) : std::next(it);
	}

	void PrewarmTerrain(const TerrainData& data, const Vec3& origin) { PrewarmTerrainImpl(data, origin); }
	void PrewarmAsync(const TreeDesc& desc) { PrewarmMeshAsync(desc); QueueGpuPrewarm(desc); }

	void PrewarmGpu(const TreeDesc& desc)
	{
		PROFILE_SCOPE("Trees.PrewarmGpu");
		GetMesh(desc, 0);   // 잡이 만든 메시를 GPU 로 (없으면 여기서 만든다)
		GetMesh(desc, 1);
		if (desc.Params.Procedural())   // 텍스처 없는 종: 잎 · 수피 텍스처를 만들지 않는다, 임포스터도 없다
		{
			return;
		}
		TreeTextures::Leaf((int)desc.Params.Leaf, desc.Params.LeavesPerCard, desc.LeafLength, desc.Params.FlowerPetals);
		TreeTextures::Bark();
		GetImpostor(desc, true);   // 먼 나무 사진 (굽기 — 렌더 타깃 · 상태를 되돌린다)
	}

	bool GetMeshInfo(const TreeDesc& desc, MeshInfo& out, int lod)
	{
		auto mesh = GetMesh(desc, lod);
		if (!mesh)
			return false;
		out.BoundsMin = mesh->BoundsMin;
		out.BoundsMax = mesh->BoundsMax;
		out.Vertices = mesh->VertexCount;
		out.Triangles = (int)((mesh->BarkIndexCount + mesh->LeafIndexCount) / 3);
		out.Branches = mesh->BranchCount;
		out.LeafCards = mesh->LeafCardCount;
		out.Positions = &mesh->Positions;
		out.Indices = &mesh->Indices;
		return true;
	}

	std::map<std::string, std::function<void(const Vec3&, bool, const TreeEmit&)>>& ExternalSources()
	{
		static std::map<std::string, std::function<void(const Vec3&, bool, const TreeEmit&)>> s;
		return s;
	}

	struct CellBuffer
	{
		ComPtr<GfxBuffer> Buffer;
		uint32_t Count = 0;
		uint64_t Serial = 0;
	};

	std::shared_ptr<CellBuffer> CreateCellBuffer(const XMFLOAT4X4* worlds, size_t count)
	{
		auto cb = std::make_shared<CellBuffer>();
		if (count == 0)
			return cb;
		std::vector<InstanceData> data(count);
		for (size_t i = 0; i < count; ++i)
		{
			data[i].World = worlds[i];
			// 색 변화 · 바람 위상 = 인스턴스마다 경로와 같은 해시 (가까이서 인스턴스마다로 바뀌어도 같은 색)
			data[i].Extra = XMFLOAT4(Hash2(worlds[i]._41, worlds[i]._43), Hash2(worlds[i]._43 * 1.7f, worlds[i]._41 * 0.9f), 0.0f, 0.0f);
		}
		D3D11_BUFFER_DESC bd = {};
		bd.Usage = D3D11_USAGE_IMMUTABLE;
		bd.ByteWidth = (UINT)(sizeof(InstanceData) * count);
		bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
		D3D11_SUBRESOURCE_DATA init = { data.data(), 0, 0 };
		Application::GetI()->GetDevice()->CreateBuffer(&bd, &init, cb->Buffer.GetAddressOf());
		cb->Count = (uint32_t)count;
		cb->Serial = ++s_CellSerial;
		return cb;
	}

	std::map<std::string, std::function<void(const Vec3&, bool, const CellEmit&)>>& ExternalCellSources()
	{
		static std::map<std::string, std::function<void(const Vec3&, bool, const CellEmit&)>> s;
		return s;
	}
	std::map<std::string, std::function<void(const Vec3&, bool, const CellEmit&)>>& NoCellSources()
	{
		static std::map<std::string, std::function<void(const Vec3&, bool, const CellEmit&)>> s;
		return s;
	}

	void SetExternalCells(const std::string& owner, std::function<void(const Vec3& eye, bool editor, const CellEmit& emit)> source)
	{
		if (source)
			ExternalCellSources()[owner] = std::move(source);
		else
			ExternalCellSources().erase(owner);
		s_RecordsValid = false;
		MarkExternalCellsDirty();
	}

	void MarkExternalCellsDirty()
	{
		s_CellCache[0].Dirty = s_CellCache[1].Dirty = true;
	}

	void SetExternalSource(const std::string& owner, std::function<void(const Vec3& eye, bool editor, const TreeEmit& emit)> source)
	{
		if (source)
			ExternalSources()[owner] = std::move(source);
		else
			ExternalSources().erase(owner);
		s_RecordsValid = false;
	}

	ImTextureID Thumbnail(const TreeDesc& desc, ImVec2& uv0, ImVec2& uv1)
	{
		Impostor* imp = GetImpostor(desc, true);
		uv0 = ImVec2(0.0f, 0.0f);
		uv1 = ImVec2(1.0f / kFrames, 1.0f);
		return imp ? (ImTextureID)imp->Albedo.Get() : (ImTextureID)nullptr;
	}

	void DrawAll(Pass pass, bool editor)
	{
		PROFILE_SCOPE("Trees");
		PROFILE_GPU("Trees");
		const int passIndex = pass == Pass::Main ? kMain : (pass == Pass::Shadow ? kShadow : kNormalDepth);
		TreeVars& v = Vars(passIndex);
		if (!v.Valid() || !EnsureLayouts())
			return;
		RenderManager* rm = RenderManager::GetI();
		const bool editorView = pass == Pass::Shadow ? rm->RenderingEditorView : editor;
		const XMMATRIX view = editorView ? rm->EditorCameraViewMatrix : rm->CameraViewMatrix;
		const XMMATRIX viewProj = editorView ? rm->EditorCameraViewProjectionMatrix : rm->CameraViewProjectionMatrix;
		const XMVECTOR camPosV = XMMatrixInverse(nullptr, view).r[3];
		const Vec3 camPos(XMVectorGetX(camPosV), XMVectorGetY(camPosV), XMVectorGetZ(camPosV));
		const bool shadow = pass == Pass::Shadow;
		XMFLOAT4 planes[6];
		ExtractPlanes(shadow ? rm->LightViewProjection : viewProj, planes);
		const int planeCount = shadow ? 5 : 6;   // 그림자: 빛 앞쪽(가까운 면) 캐스터도 그림자를 드리운다
		// 그림자 LOD: 잎 카드는 그림자 맵에 여러 겹 칠해져(가까운 숲 = 그림자 픽셀 수천만) GPU 를 가장 많이 쓴다.
		// LOD1 은 카드 수가 절반이지만 카드가 커서 칠하는 면적은 거의 같다 → 픽셀을 줄이는 건 임포스터(빛을 바라보는 사각형 한 장)뿐.
		// 임포스터 한 프레임(256 px)의 텍셀이 캐스케이드 텍셀의 3.5 배 이하면(그림자 PCF 흐림과 비슷) 임포스터로 그린다
		constexpr float kShadowImpostorTexels = 900.0f;   // 나무 지름 / 캐스케이드 텍셀
		const float shadowTexel = shadow ? rm->ShadowTexelWorld : 0.0f;

		Stats stats;
		const int lodPass = shadow ? kShadow : kMain;   // 본 패스와 깊이 패스는 같은 목록

		// ---- 화면 하나에 한 번: 나무 목록 (종류 준비, 경계 구, 거리)
		if (!s_RecordsValid || s_RecordsEditor != editorView || s_RecordsFrame != SceneCulling::FrameIndex())
		{
			PROFILE_SCOPE("Trees.Collect");
			s_Records.clear();
			for (auto& kv : s_Batches)
				kv.second.Used = false;
			struct Proto
			{
				const TreeDesc* Desc = nullptr;
				Batch* B = nullptr;
				Vec3 BoundsCenter;
				float BoundsRadius = 0.0f;
			};
			auto prepare = [&](const TreeDesc& desc) {
				Proto p;
				auto mesh = GetMesh(desc, 0);
				if (!mesh || mesh->VertexCount == 0)
					return p;
				p.Desc = &desc;
				p.B = &s_Batches[desc.Hash()];   // 노드 기반 맵: 나중에 넣어도 이 포인터는 그대로
				p.B->Desc = &desc;
				p.B->Used = true;
				p.BoundsCenter = (mesh->BoundsMin + mesh->BoundsMax) * 0.5f;
				p.BoundsRadius = (mesh->BoundsMax - mesh->BoundsMin).Length() * 0.5f;
				return p;
			};
			auto record = [&](const Proto& proto, const XMFLOAT4X4& world, float tint, float phase) {
				if (proto.B == nullptr)
					return;
				const Vec3 pos(world._41, world._42, world._43);
				const float sx = Vec3(world._11, world._12, world._13).Length();
				const float sy = Vec3(world._21, world._22, world._23).Length();
				TreeRecord r;
				r.Dist = (pos - camPos).Length() / (std::max)(sy, 0.05f);
				if (r.Dist >= proto.Desc->CullDistance)
					return;
				const Vec3& bc = proto.BoundsCenter;
				r.B = proto.B;
				r.World = world;
				r.Center = pos + Vec3(bc.x * sx, bc.y * sy, bc.z * sx);
				r.Radius = proto.BoundsRadius * (std::max)(sx, sy);
				r.Tint = tint;
				r.Phase = phase;
				r.CastShadows = proto.Desc->CastShadows;
				r.LayerBit = s_RecordLayer;
				s_Records.push_back(r);
			};
			// Tree 컴포넌트
			std::optional<Profiler::Scope> collectRecords;
			collectRecords.emplace("Trees.Collect.Records");
			for (Tree* tree : Tree::All())
			{
				if (!tree->IsDrawable())
					continue;
				XMFLOAT4X4 world;
				XMStoreFloat4x4(&world, tree->GetGameObject()->GetTransform()->GetWorldMatrix());
				s_RecordLayer = 1u << (tree->GetGameObject()->GetLayerIndex() & 31);
				// Skeletal: 인스턴스 Extra.y = 시뮬레이션 칸 (나무마다 제 바람 — 바람 위상 대신)
				float phase = Hash2(world._41, world._43);
				if (tree->Desc.Params.Skeletal)
					if (SkelGroup* g = SkelGroupFor(tree->Desc))
						phase = (float)SkelSlot(*g, tree, world);
				record(prepare(tree->Desc), world, 0.5f, phase);
			}
			// 지형에 칠한 나무
			for (Terrain* terrain : Terrain::GetActiveTerrains())
			{
				auto data = terrain->GetTerrainData();
				if (!data || !terrain->IsEnabled() || !terrain->GetDraw() || (terrain->GetGameObject() && !terrain->GetGameObject()->IsActiveInHierarchy()))
					continue;
				if (data->TreeInstances.empty() || data->TreePrototypes.empty())
					continue;
				const TerrainCache& cache = TerrainWorlds(*data, terrain->GetPosition());
				s_RecordLayer = 1u << ((terrain->GetGameObject() ? terrain->GetGameObject()->GetLayerIndex() : 0) & 31);
				std::vector<Proto> protos;
				for (const TreeDesc& d : data->TreePrototypes)
					protos.push_back(prepare(d));
				for (size_t i = 0; i < data->TreeInstances.size(); ++i)
				{
					const TerrainTreeInstance& t = data->TreeInstances[i];
					if (t.Prototype < 0 || t.Prototype >= (int)protos.size())
						continue;
					float phase = Hash2(t.X * 97.0f, t.Z * 131.0f);
					if (protos[t.Prototype].Desc && protos[t.Prototype].Desc->Params.Skeletal)   // 지형 나무는 칸 0 을 같이 쓴다
						if (SkelGroup* g = SkelGroupFor(*protos[t.Prototype].Desc))
							phase = (float)SkelSlot(*g, nullptr, cache.Worlds[i]);
					record(protos[t.Prototype], cache.Worlds[i], t.Tint, phase);
				}
			}
			// 바깥 나무 (PCG 바이옴 식생)
			for (auto& [owner, source] : ExternalSources())
			{
				if (!source)
					continue;
				s_RecordLayer = 1u;
				source(camPos, editorView, [&](const TreeDesc& desc, const XMFLOAT4X4* worlds, size_t count) {
					const Proto proto = prepare(desc);
					if (!proto.B)
						return;
					SkelGroup* sg = desc.Params.Skeletal ? SkelGroupFor(desc) : nullptr;
					for (size_t i = 0; i < count; ++i)
					{
						const float h = Hash2(worlds[i]._41, worlds[i]._43);
						record(proto, worlds[i], h, sg ? (float)SkelSlot(*sg, nullptr, worlds[i]) : Hash2(worlds[i]._43 * 1.7f, worlds[i]._41 * 0.9f));
					}
				});
			}
			// 바깥 셀 (PCG): 가까운 큰 나무 셀은 인스턴스마다 (위 기록 — LOD0 정밀 · 오클루전), 나머지는 셀째 (정점 셰이더가 LOD).
			//  종마다 준비 (메시 · 묶음) 는 한 번만 — 셀 수천 x 종 목록마다 메시 키 문자열 · 맵을 찾으면 프레임마다 20 ms 였다
			collectRecords.reset();
			CellCache& cache = s_CellCache[editorView ? 1 : 0];
			const uint32_t frameNow = SceneCulling::FrameIndex();
			// 셀이 바뀌었으면 (불러오는 중엔 거의 매 프레임) 4 프레임에 한 번만
			const bool rebuildCells = !cache.Valid || (cache.Dirty && frameNow - cache.Frame >= 4) || (camPos - cache.Eye).Length() > kCellCacheMove
				|| frameNow - cache.Frame > kCellCacheFrames;
			if (!rebuildCells)
			{
				// 지난 목록: 묶음이 버려지지 않게 표시하고 가까운 나무 기록을 붙인다
				for (const CellRecord& c : cache.Cells)
					c.B->Used = true;
				for (const TreeRecord& r : cache.Near)
					r.B->Used = true;
				s_Records.insert(s_Records.end(), cache.Near.begin(), cache.Near.end());
			}
			std::optional<Profiler::Scope> cellsScope;
			if (rebuildCells)
				cellsScope.emplace("Trees.Collect.Cells");
			static std::unordered_map<const TreeDesc*, Proto> protoCache;
			protoCache.clear();
			s_CellRecords.clear();
			const size_t nearBegin = s_Records.size();
			for (auto& [owner, source] : (rebuildCells ? ExternalCellSources() : NoCellSources()))
			{
				if (!source)
					continue;
				s_RecordLayer = 1u;
				source(camPos, editorView, [&](const CellDraw& c) {
					if (c.Desc == nullptr || c.Count == 0 || !c.Instances || !c.Instances->Buffer)
						return;
					auto pc = protoCache.find(c.Desc);
					if (pc == protoCache.end())
						pc = protoCache.emplace(c.Desc, prepare(*c.Desc)).first;
					const Proto& proto = pc->second;
					if (!proto.B)
						return;
					const TreeDesc& d = *c.Desc;
					const float reach = proto.BoundsRadius * 2.0f * c.MaxScale;
					const Vec3 mn = c.Min - Vec3(reach, 0.5f, reach), mx = c.Max + Vec3(reach, reach, reach);
					const float dmin = NearDistance(camPos, mn, mx);
					if (dmin / (std::max)(c.MaxScale, 0.05f) >= d.CullDistance)
						return;
					if (c.Worlds && d.Params.Height >= 4.0f && dmin / (std::max)(c.MaxScale, 0.05f) < d.BillboardDistance * 1.1f)
					{
						PROFILE_SCOPE("Trees.Collect.Near");
						for (size_t i = 0; i < c.Count; ++i)
						{
							const XMFLOAT4X4& w = c.Worlds[i];
							const size_t before = s_Records.size();
							record(proto, w, Hash2(w._41, w._43), Hash2(w._43 * 1.7f, w._41 * 0.9f));
							if (s_Records.size() > before && c.ShadowDistance < 1e8f)
								s_Records.back().CastShadows &= (Vec3(w._41, w._42, w._43) - camPos).Length() < c.ShadowDistance;
						}
						return;
					}
					CellRecord r;
					r.B = proto.B;
					r.Instances = c.Instances;
					r.Count = (uint32_t)c.Count;
					r.Min = mn;
					r.Max = mx;
					r.MinScale = (std::max)(c.MinScale, 0.05f);
					r.MaxScale = (std::max)(c.MaxScale, 0.05f);
					r.Radius = proto.BoundsRadius;
					r.CastShadows = d.CastShadows && c.ShadowDistance > 0.0f;
					r.ShadowDistance = c.ShadowDistance;
					s_CellRecords.push_back(std::move(r));
				});
			}
			if (rebuildCells)
			{
				cache.Cells.swap(s_CellRecords);
				cache.Near.assign(s_Records.begin() + (ptrdiff_t)nearBegin, s_Records.end());
				cache.Eye = camPos;
				cache.Frame = frameNow;
				cache.Valid = true;
				cache.Dirty = false;
			}
			s_ActiveCells = &cache.Cells;
			// 다른 화면 종류의 캐시가 가리키는 묶음도 지킨다 (곧 다시 쓴다)
			for (const CellRecord& c : s_CellCache[editorView ? 0 : 1].Cells)
				c.B->Used = true;
			for (const TreeRecord& r : s_CellCache[editorView ? 0 : 1].Near)
				r.B->Used = true;
			// 설정이 바뀌어 쓰이지 않는 묶음은 버린다 (TreeDesc 포인터가 사라졌을 수 있다). 다른 노드 포인터는 그대로
			for (auto it = s_Batches.begin(); it != s_Batches.end();)
				it = it->second.Used ? std::next(it) : s_Batches.erase(it);
			s_RecordsValid = true;
			s_RecordsEditor = editorView;
			s_RecordsFrame = SceneCulling::FrameIndex();
			s_ListsSerial = ~0u;
		}

		// ---- Skeletal 나무의 본 바람 (프레임마다 한 번 — 그 프레임의 모든 패스 · 화면이 같은 자세를 쓴다: 깊이 사전 패스와 EQUAL)
		SimulateSkeletal(Application::GetI()->GetDeviceContext());

		// ---- 이번 패스: 절두체 → LOD (+ 섞기). 본 패스는 같은 화면의 깊이 패스 목록을 그대로 쓴다
		const bool reuse = !shadow && s_ListsSerial == s_ViewSerial && s_ListsEditor == editor && s_ListsPass == lodPass;
		if (reuse)
			stats.Trees = s_ListsTrees;
		else
		{
			PROFILE_SCOPE("Trees.Cull");
			for (auto& kv : s_Batches)
			{
				for (auto& list : kv.second.Lists)
					list.clear();
				for (auto& list : kv.second.Spheres)
					list.clear();
			}
			for (const TreeRecord& r : s_Records)
			{
				if (shadow && !r.CastShadows)
					continue;
				if (!(r.LayerBit & RenderLayers::ActiveMask()))
					continue;   // Camera / Light 의 Culling Mask
				bool inside = true;
				for (int i = 0; i < planeCount && inside; ++i)
					inside = planes[i].x * r.Center.x + planes[i].y * r.Center.y + planes[i].z * r.Center.z + planes[i].w >= -r.Radius;
				if (!inside)
					continue;
				const TreeDesc& desc = *r.B->Desc;
				const float d = r.Dist;
				Batch& b = *r.B;
				auto emit = [&](int lod, float t, float side) {
					InstanceData inst;
					inst.World = r.World;
					inst.Extra = XMFLOAT4(r.Tint, r.Phase, t, side);
					b.Lists[lod].push_back(inst);
					b.Spheres[lod].push_back(XMFLOAT4(r.Center.x, r.Center.y, r.Center.z, r.Radius * 1.1f));   // 바람에 흔들리는 만큼 넉넉히
				};
				const float l1 = desc.LodDistance, lc = desc.CullDistance;
				const float l2 = HasImpostor(desc) ? desc.BillboardDistance : lc;   // 임포스터 없는 종: LOD1 이 끝까지
				const float b1 = l1 * 0.1f, b2 = l2 * 0.1f, bc2 = lc * 0.05f;
				++stats.Trees;
				if (shadow)
				{
					int lod = d < l1 ? 0 : (d < l2 ? 1 : 2);
					// 임포스터가 없는 종 (Billboard ≥ Cull — 텍스처 없는 Skeletal) 은 먼 캐스케이드도 메시로
					if (shadowTexel > 0.0f && 2.0f * r.Radius / shadowTexel <= kShadowImpostorTexels && HasImpostor(desc))
						lod = 2;
					emit(lod, 0.0f, 0.0f);
					continue;
				}
				if (d < l1 - b1 * 0.5f) emit(0, 0, 0);
				else if (d < l1 + b1 * 0.5f) { const float t = (d - (l1 - b1 * 0.5f)) / b1; emit(0, t, 0); emit(1, t, 1); }
				else if (d < l2 - b2 * 0.5f) emit(1, 0, 0);
				else if (d < l2 + b2 * 0.5f) { const float t = (d - (l2 - b2 * 0.5f)) / b2; emit(1, t, 0); emit(2, t, 1); }
				else if (d < lc - bc2) emit(2, 0, 0);
				else emit(2, (d - (lc - bc2)) / bc2, 0);   // 멀어지며 사라짐
			}
			// 셀: 절두체 (넓힌 상자) → 셀의 가까운 · 먼 거리 (배율로 나눈) 가 걸치는 단계마다 한 칸
			for (auto& kv : s_Batches)
				for (auto& list : kv.second.CellLists)
					list.clear();
			for (const CellRecord& c : *s_ActiveCells)
			{
				if (shadow && !c.CastShadows)
					continue;
				if (!(1u & RenderLayers::ActiveMask()))
					continue;
				const Vec3 center = (c.Min + c.Max) * 0.5f, ext = (c.Max - c.Min) * 0.5f;
				bool inside = true;
				for (int i = 0; i < planeCount && inside; ++i)
					inside = planes[i].x * center.x + planes[i].y * center.y + planes[i].z * center.z + planes[i].w
						+ fabsf(planes[i].x) * ext.x + fabsf(planes[i].y) * ext.y + fabsf(planes[i].z) * ext.z >= 0.0f;
				if (!inside)
					continue;
				const TreeDesc& desc = *c.B->Desc;
				if (shadow && NearDistance(camPos, c.Min, c.Max) > c.ShadowDistance)
					continue;
				const float dmin = NearDistance(camPos, c.Min, c.Max) / c.MaxScale;
				const float dmax = FarDistance(camPos, c.Min, c.Max) / c.MinScale;
				// 그림자: 캐스케이드 텍셀보다 작은 식물은 임포스터로 (CPU 경로와 같은 규칙)
				const bool hasImp = HasImpostor(desc);
				const bool shadowImp = shadow && hasImp && shadowTexel > 0.0f && 2.0f * c.Radius * c.MaxScale / shadowTexel <= kShadowImpostorTexels;
				for (int lod = 0; lod < 3; ++lod)
				{
					XMFLOAT4 range;
					if (shadowImp)
					{
						if (lod != 2)
							continue;
						range = { 0.0f, desc.CullDistance, 0.0f, 0.0f };
					}
					else if (!LodRangeOf(desc, lod, shadow, range))
						continue;
					if (dmax < range.x - range.z * 0.5f || dmin >= range.y + range.w * 0.5f)
						continue;
					c.B->CellLists[lod].push_back({ c.Instances->Buffer.Get(), c.Count, c.Instances->Serial, range });
				}
				stats.Trees += (int)c.Count;
			}
			s_ListsSerial = s_ViewSerial;
			s_ListsEditor = editor;
			s_ListsPass = lodPass;
			s_ListsTrees = stats.Trees;
		}

		// ---- 임포스터는 그리기 전에 굽는다 (굽기가 효과 변수를 바꾸므로)
		for (auto& kv : s_Batches)
			if ((!kv.second.Lists[2].empty() || !kv.second.CellLists[2].empty()) && HasImpostor(*kv.second.Desc))
				GetImpostor(*kv.second.Desc, true);

		// ---- 패스 공통 값
		GfxContext* dc = Application::GetI()->GetDeviceContext();
		XMFLOAT4 viewPos(camPos.x, camPos.y, camPos.z, 0.0f);
		if (pass == Pass::Main)
		{
			static const XMMATRIX toTex(0.5f, 0.0f, 0.0f, 0.0f, 0.0f, -0.5f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.5f, 0.5f, 0.0f, 1.0f);
			Effects::InstancedBasicFX->SetViewProj(viewProj);
			SetMatrix(v.Fx, "gViewProjTex", viewProj * toTex);
			ShaderSetting setting = UMaterial::GetDefault()->GetShaderSetting();
			setting.UseShadowMap = 1;
			setting.UseSsaoMap = 1;   // SSAO (Volume 이 끄면 흰 맵)
			Effects::InstancedBasicFX->SetShaderSetting(setting);
		}
		else if (pass == Pass::NormalDepth)
		{
			SetMatrix(v.Fx, "gView", view);
			SetMatrix(v.Fx, "gWorldViewProj", viewProj);
		}
		else
		{
			// 임포스터 그림자는 빛을 바라본다: 방향광 = 빛 쪽 방향, 스포트/점광 = 광원 위치
			XMFLOAT4 light(0, 1, 0, 0);
			if (auto* sl = v.Fx->GetVariableByName("gShadowLight")->AsVector(); sl && sl->IsValid())
				sl->GetFloatVector(&light.x);
			viewPos = XMFLOAT4(light.x, light.y, light.z, light.w > 0.5f ? 0.0f : 1.0f);
		}
		SetVec(v.ViewPos, viewPos);
		// 수피 테셀레이션: 1 m 에서 변 3 mm 를 바란다 (멀수록 길게), 최대 32 나눔, 20 m 너머는 나누지 않는다, 화면 밖 패치는 버린다 (여유 5 cm = 골 깊이)
		const bool barkTess = !shadow && v.BarkTess && v.BarkTess->IsValid();
		if (barkTess)
		{
			if (v.TessViewProj && v.TessViewProj->IsValid())
				v.TessViewProj->SetMatrix(reinterpret_cast<const float*>(&viewProj));
			SetVec(v.TessEye, XMFLOAT4(camPos.x, camPos.y, camPos.z, 0.003f));
			SetVec(v.TessParams, XMFLOAT4(0.0f, 0.0f, 32.0f, 20.0f));
			SetVec(v.TessCull, XMFLOAT4(1.0f, 0.05f, 0.0f, 0.0f));
		}

		ComPtr<GfxDepthStencilState> prevDSS;
		UINT prevRef = 0;
		dc->OMGetDepthStencilState(prevDSS.GetAddressOf(), &prevRef);
		ComPtr<GfxRasterizerState> prevRS;
		dc->RSGetState(prevRS.GetAddressOf());
		dc->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

		PROFILE_SCOPE("Trees.Draw");
		// 본 패스 + 이 뷰의 Hi-Z 가 있으면 (오클루전 컬링) 가려진 나무를 GPU 가 뺀다
		const bool occlusion = pass == Pass::Main && OcclusionCulling::HasHiZ();
		for (auto& kv : s_Batches)
		{
			Batch& b = kv.second;
			const bool anyCells = !b.CellLists[0].empty() || !b.CellLists[1].empty() || !b.CellLists[2].empty();
			if (b.Lists[0].empty() && b.Lists[1].empty() && b.Lists[2].empty() && !anyCells)
				continue;
			Impostor* imp = b.Lists[2].empty() && b.CellLists[2].empty() ? nullptr : GetImpostor(*b.Desc, false);
			SetLook(v, *b.Desc, imp, (std::max)(0.0f, WeatherState::Get().WindStrength));   // 날씨 바람 (돌풍) 배율
			// ---- 셀째: 셀 버퍼를 그대로, 정점 셰이더가 인스턴스마다 이 단계인지 (거리 범위) · 디더 문턱을 고른다
			if (anyCells)
			{
				SetVec(v.LodEye, XMFLOAT4(camPos.x, camPos.y, camPos.z, shadow ? 2.0f : 1.0f));
				for (int lod = 0; lod < 3; ++lod)
				{
					std::vector<CellSegment>& segs = b.CellLists[lod];
					if (segs.empty() || (lod == 2 && !imp))
						continue;
					std::shared_ptr<GpuMesh> mesh = lod < 2 ? GetMesh(*b.Desc, lod) : nullptr;
					if (lod < 2 && (!mesh || !mesh->VB))
						continue;
					// 같은 범위 (보통 하나 — 그림자는 임포스터로 돌린 셀이 따로) 끼리 큰 버퍼 하나로 합쳐 그리기 한 번
					std::sort(segs.begin(), segs.end(), [](const CellSegment& x, const CellSegment& y) {
						return x.Range.x != y.Range.x ? x.Range.x < y.Range.x : x.Serial < y.Serial; });
					std::vector<CellSegment> merged;
					for (size_t i = 0; i < segs.size();)
					{
						size_t j = i;
						uint32_t total = 0;
						uint64_t sig = 1469598103934665603ull;
						while (j < segs.size() && segs[j].Range.x == segs[i].Range.x && segs[j].Range.y == segs[i].Range.y && segs[j].Range.z == segs[i].Range.z && segs[j].Range.w == segs[i].Range.w)
						{
							total += segs[j].Count;
							sig = (sig ^ segs[j].Serial) * 1099511628211ull;
							++j;
						}
						if (j - i == 1)
						{
							merged.push_back(segs[i]);
							i = j;
							continue;
						}
						// 묶음 버퍼: 종 · 단계 · 범위 · 화면 · 패스 (그림자는 조각마다 담는 셀이 달라 따로 — 같은 프레임에 덮어 복사하지 않게)
						const int mergedPass = !shadow ? 0 : (ShadowRenderer::Current.Directional ? 1 + (std::max)(0, ShadowRenderer::Current.Cascade) : 9);
						uint64_t key = (uint64_t)b.Desc->Hash() * 1099511628211ull;
						key = (key ^ (uint64_t)(lod * 31 + mergedPass * 997 + (editor ? 7919 : 0))) * 1099511628211ull;
						key = (key ^ (uint64_t)(segs[i].Range.x * 16.0f) ^ ((uint64_t)(segs[i].Range.y * 16.0f) << 24)) * 1099511628211ull;
						MergedCells& m = s_MergedCells[key];
						m.LastUsed = SceneCulling::FrameIndex();
						if (m.Capacity < total)
						{
							m.Capacity = (std::max)(total, m.Capacity + m.Capacity / 2);
							D3D11_BUFFER_DESC bd = {};
							bd.Usage = D3D11_USAGE_DEFAULT;
							bd.ByteWidth = m.Capacity * (UINT)sizeof(InstanceData);
							bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
							m.Buffer.Reset();
							Application::GetI()->GetDevice()->CreateBuffer(&bd, nullptr, m.Buffer.GetAddressOf());
							m.Filled = 0;
						}
						if (m.Buffer)
						{
							if (m.Filled != sig)
							{
								UINT offset = 0;
								for (size_t k = i; k < j; ++k)
								{
									const D3D11_BOX box = { 0, 0, 0, segs[k].Count * (UINT)sizeof(InstanceData), 1, 1 };
									dc->CopySubresourceRegion(m.Buffer.Get(), 0, offset, 0, 0, segs[k].Buffer, 0, &box);
									offset += segs[k].Count * (UINT)sizeof(InstanceData);
								}
								m.Filled = sig;
							}
							merged.push_back({ m.Buffer.Get(), total, sig, segs[i].Range });
						}
						i = j;
					}
					XMFLOAT4 current(-1.0f, -1.0f, -1.0f, -1.0f);
					for (const CellSegment& seg : merged)
					{
						if (seg.Range.x != current.x || seg.Range.y != current.y || seg.Range.z != current.z || seg.Range.w != current.w)
						{
							current = seg.Range;
							SetVec(v.LodRange, current);
						}
						if (lod < 2)
						{
							const UINT strides[2] = { sizeof(TreeVertex), sizeof(InstanceData) }, offsets[2] = { 0, 0 };
							GfxBuffer* vbs[2] = { mesh->VB.Get(), seg.Buffer };
							dc->IASetInputLayout(s_MeshLayout.Get());
							dc->IASetVertexBuffers(0, 2, vbs, strides, offsets);
							dc->IASetIndexBuffer(mesh->IB.Get(), DXGI_FORMAT_R32_UINT, 0);
							if (mesh->BarkIndexCount > 0)
							{
								v.Bark->GetPassByIndex(0)->Apply(0, dc);
								dc->DrawIndexedInstanced(mesh->BarkIndexCount, seg.Count, 0, 0, 0);
								++stats.DrawCalls;
							}
							if (mesh->LeafIndexCount > 0)
							{
								v.Leaf->GetPassByIndex(0)->Apply(0, dc);
								dc->DrawIndexedInstanced(mesh->LeafIndexCount, seg.Count, mesh->BarkIndexCount, 0, 0);
								++stats.DrawCalls;
							}
						}
						else
						{
							const UINT stride = sizeof(InstanceData), offset = 0;
							GfxBuffer* none = nullptr;
							UINT zero = 0;
							GfxBuffer* inst = seg.Buffer;
							dc->IASetVertexBuffers(0, 1, &none, &zero, &zero);
							dc->IASetVertexBuffers(1, 1, &inst, &stride, &offset);
							dc->IASetInputLayout(s_ImpostorLayout.Get());
							v.Impostor->GetPassByIndex(0)->Apply(0, dc);
							dc->DrawInstanced(6, seg.Count, 0, 0);
							++stats.DrawCalls;
						}
						++stats.CellDraws;
					}
				}
				SetVec(v.LodEye, XMFLOAT4(camPos.x, camPos.y, camPos.z, 0.0f));   // 아래 CPU 목록은 인스턴스 값 (Extra.zw)
			}
			for (int lod = 0; lod < 2; ++lod)
			{
				if (b.Lists[lod].empty())
					continue;
				auto mesh = GetMesh(*b.Desc, lod);
				if (!mesh || !mesh->VB)
					continue;
				const UINT count = (UINT)b.Lists[lod].size();
				// 오클루전 컬링 (본 패스): 이 뷰의 Hi-Z 로 가려진 나무를 GPU 가 빼고 간접 그리기
				if (occlusion)
				{
					const OcclusionCulling::ListDraw draws[2] = {
						{ { mesh->BarkIndexCount, 0, 0, 0, 0 }, true },
						{ { mesh->LeafIndexCount, 0, mesh->BarkIndexCount, 0, 0 }, true } };
					const int list = OcclusionCulling::CullList(dc, b.Lists[lod].data(), sizeof(InstanceData), count, &b.Spheres[lod][0].x, draws, 2);
					if (list >= 0)
					{
						const UINT stride = sizeof(TreeVertex), offset = 0;
						GfxBuffer* vb = mesh->VB.Get();
						dc->IASetInputLayout(s_MeshLayout.Get());
						dc->IASetVertexBuffers(0, 1, &vb, &stride, &offset);
						dc->IASetIndexBuffer(mesh->IB.Get(), DXGI_FORMAT_R32_UINT, 0);
						if (mesh->BarkIndexCount > 0)
						{
							PROFILE_GPU(lod == 0 ? "LOD0 Bark" : "LOD1 Bark");
							const bool tess = barkTess && lod == 0 && b.Desc->Params.Skeletal;
							if (tess)
								dc->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_3_CONTROL_POINT_PATCHLIST);
							(tess ? v.BarkTess : v.Bark)->GetPassByIndex(0)->Apply(0, dc);
							OcclusionCulling::DrawList(dc, list, 0, 1);
							if (tess)
							{
								dc->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
								dc->ClearTessellationShaders();   // 다음 그리기 (잎 · 하늘 · 후처리) 가 버려지지 않게
							}
							++stats.DrawCalls;
						}
						if (mesh->LeafIndexCount > 0)
						{
							PROFILE_GPU(lod == 0 ? "LOD0 Leaves" : "LOD1 Leaves");
							v.Leaf->GetPassByIndex(0)->Apply(0, dc);
							OcclusionCulling::DrawList(dc, list, 1, 1);
							++stats.DrawCalls;
						}
						(lod == 0 ? stats.Lod0 : stats.Lod1) += (int)count;
						continue;
					}
				}
				GfxBuffer* inst = UploadInstances(dc, b.Lists[lod]);
				if (!inst)
					continue;
				const UINT strides[2] = { sizeof(TreeVertex), sizeof(InstanceData) }, offsets[2] = { 0, 0 };
				GfxBuffer* vbs[2] = { mesh->VB.Get(), inst };
				dc->IASetInputLayout(s_MeshLayout.Get());
				dc->IASetVertexBuffers(0, 2, vbs, strides, offsets);
				dc->IASetIndexBuffer(mesh->IB.Get(), DXGI_FORMAT_R32_UINT, 0);
				if (mesh->BarkIndexCount > 0)
				{
					PROFILE_GPU(lod == 0 ? "LOD0 Bark" : "LOD1 Bark");   // Profiler 창: 단계별 GPU 시간
					// Skeletal 의 가까운 수피 (LOD0) 는 테셀레이션으로 골을 실제로 파낸다 (본 · 깊이 프리패스가 같은 조건)
					const bool tess = barkTess && lod == 0 && b.Desc->Params.Skeletal;
					if (tess)
						dc->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_3_CONTROL_POINT_PATCHLIST);
					(tess ? v.BarkTess : v.Bark)->GetPassByIndex(0)->Apply(0, dc);
					dc->DrawIndexedInstanced(mesh->BarkIndexCount, count, 0, 0, 0);
					if (tess)
					{
						dc->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
						dc->ClearTessellationShaders();   // 다음 그리기 (잎 · 하늘 · 후처리) 가 버려지지 않게
					}
					++stats.DrawCalls;
				}
				if (mesh->LeafIndexCount > 0)
				{
					PROFILE_GPU(lod == 0 ? "LOD0 Leaves" : "LOD1 Leaves");
					v.Leaf->GetPassByIndex(0)->Apply(0, dc);
					dc->DrawIndexedInstanced(mesh->LeafIndexCount, count, mesh->BarkIndexCount, 0, 0);
					++stats.DrawCalls;
				}
				(lod == 0 ? stats.Lod0 : stats.Lod1) += (int)count;
			}
			if (imp && !b.Lists[2].empty() && occlusion)
			{
				const OcclusionCulling::ListDraw draws[1] = { { { 6, 0, 0, 0, 0 }, false } };
				const int list = OcclusionCulling::CullList(dc, b.Lists[2].data(), sizeof(InstanceData), (uint32_t)b.Lists[2].size(), &b.Spheres[2][0].x, draws, 1);
				if (list >= 0)
				{
					PROFILE_GPU("Impostors");
					GfxBuffer* none = nullptr;
					UINT zero = 0;
					dc->IASetVertexBuffers(0, 1, &none, &zero, &zero);
					dc->IASetInputLayout(s_ImpostorLayout.Get());
					v.Impostor->GetPassByIndex(0)->Apply(0, dc);
					OcclusionCulling::DrawList(dc, list, 0, 1);
					++stats.DrawCalls;
					stats.Billboards += (int)b.Lists[2].size();
					continue;
				}
			}
			if (imp && !b.Lists[2].empty())
			{
				GfxBuffer* inst = UploadInstances(dc, b.Lists[2]);
				if (inst)
				{
					PROFILE_GPU("Impostors");
					const UINT stride = sizeof(InstanceData), offset = 0;
					GfxBuffer* none = nullptr;
					UINT zero = 0;
					dc->IASetVertexBuffers(0, 1, &none, &zero, &zero);
					dc->IASetVertexBuffers(1, 1, &inst, &stride, &offset);
					dc->IASetInputLayout(s_ImpostorLayout.Get());
					v.Impostor->GetPassByIndex(0)->Apply(0, dc);
					dc->DrawInstanced(6, (UINT)b.Lists[2].size(), 0, 0);
					++stats.DrawCalls;
					stats.Billboards += (int)b.Lists[2].size();
				}
			}
		}
		// 다음 그리기(다른 효과)를 위해 두 번째 정점 슬롯을 비운다
		GfxBuffer* none = nullptr;
		UINT zero = 0;
		dc->IASetVertexBuffers(1, 1, &none, &zero, &zero);
		dc->OMSetDepthStencilState(prevDSS.Get(), prevRef);
		dc->RSSetState(prevRS.Get());
		if (pass == Pass::Main)
			s_Stats[editor ? 1 : 0] = stats;

	}
}
