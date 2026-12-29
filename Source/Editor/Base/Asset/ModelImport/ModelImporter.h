/**
 * @file ModelImporter.h
 * @brief glTF 2.0 모델 원본(`Content/<x>/raw/models/` 의 `.glb`, `.gltf`, `.vrm`)을 엔진 에셋으로 임포트합니다. 결과는 `Content/<x>/resource/models/` 의 `.mesh`, 스켈레톤, 부착 메시, 애니메이션 클립입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/pair.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/File/FileWritePolicy.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/Name/hashed_string.h"

#include "Editor/Base/Asset/ModelImport/ToonMaterialDef.h"
#include "Editor/Base/Asset/ModelImport/VrmAvatarDef.h"

#include "Engine/Animation/AnimationClip.h"
#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Rendering/Graphics/Mesh/MeshAssetFormat.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    class AssetPaths;
    class TaskSubsystem;
    struct BodySurfaceTransfer;
    struct MeshVertex;
    template <typename TStage>
    class BakeStepKey; // Engine/Data/Asset/BakeStepList.h
} // namespace sw

namespace sw::editor
{
    struct AssetImportInputList;
    struct AssetImportSummary;
    struct AssetSourceBatch;
    struct ModelImportRule;

    class ModelImportConfig;

    /** @brief 원본 해시에 섞는 실행 공통 재료입니다(`ModelImporter::computeSourceHash`). 기본 에셋 표와 견본은 한 실행에 한 번 읽습니다. */
    struct ModelImportHashInput
    {
        string _toonTemplateText; ///< VRM 머티리얼의 견본 글
        string _pbrTemplateText;  ///< 그 밖의 머티리얼 견본 글

        /**
         * @brief 재료를 모읍니다. 기본 에셋 표나 견본을 못 읽으면 그 까닭이 오류입니다.
         * @details 일괄 임포트가 한 번 멈춘다. 빈 글로 접으면 원본마다 같은 오류가 되풀이되고, 빈 글을 먼저 쓰는 길이 생기면 해시가 말없이 달라진다(D4-09).
         *          꺼낸 이미지의 자리 · 쓰임은 glTF 머티리얼 칸이 정해(`ModelImportMaterial::writeEmbeddedImage`) 설정 글을 섞지 않는다.
         */
        [[nodiscard]] static expected<ModelImportHashInput> collect();
    };

    /**
     * @struct ModelImportAttachment
     * @brief 본 아래에 붙어 있던 스킨 없는 메시 하나입니다. 무기, 투구, 방패가 해당합니다. 메시는 노드 로컬 공간이며, 부모 본 기준 변환을 함께 가집니다.
     */
    struct ModelImportAttachment
    {
        string        _name;
        string        _fileStem; ///< 출력 파일 이름(소문자, 겹치면 번호를 붙인다)
        MeshAssetData _mesh;
        hashed_string _parentBone;
        BoneTransform _localTransform;
    };

    /**
     * @struct ModelImportClip
     * @brief 임포트한 클립 하나와 그 압축 결과(압축률, 최대 오차)입니다.
     */
    struct ModelImportClip
    {
        AnimationClip       _clip;
        string              _fileStem; ///< 출력 파일 이름(소문자). 한 원본 안에서 겹치면 임포트 오류다
        AnimationCodecStats _stats;
    };

    /**
     * @struct ModelImportSection
     * @brief 본 메시의 구간 하나(머티리얼 하나 × 1인칭 가시성 하나의 삼각형 범위)입니다. 머티리얼 값은 결과의 머티리얼 표(툰 · PBR)에서 `_materialIndex` 로 찾는다.
     */
    struct ModelImportSection
    {
        string             _fileStem;        ///< 머티리얼 파일 이름(소문자). 다른 머티리얼과 겹치면 임포트 오류다. 같은 머티리얼의 구간은 같은 이름이다
        string             _sectionName;     ///< 본 메시의 구간 이름(`MeshSection::_name`)
        uint32             _firstIndex{ 0 }; ///< 구간의 첫 인덱스(삼각형 단위)
        uint32             _indexCount{ 0 };
        uint32             _materialIndex{ 0 }; ///< glTF 머티리얼 번호(`ModelImportResult::_listToonMaterial` · `_listPBRMaterial` 의 칸)
        MeshViewVisibility _personVisibility{ MeshViewVisibility::Both };
        string             _sourceMaterial; ///< 원본의 날 머티리얼 이름(`MeshSection::_sourceMaterial` — 다시 임포트할 때 구간 이름을 지키는 열쇠)
        string             _sourceNode;     ///< 이 구간의 첫 삼각형이 온 원본 메시 이름
    };

    /**
     * @struct ModelImportTexture
     * @brief 머티리얼이 쓰는 glTF 텍스처 하나의 원본 이미지입니다. 내장 바이트를 그대로 담습니다.
     */
    struct ModelImportTexture
    {
        string        _fileStem;   ///< 원본 이미지 파일 이름(소문자, 확장자 없음)
        string        _extension;  ///< ".png" · ".jpg"
        string        _sourcePath; ///< 바깥 이미지 파일이면 그 디스크 경로(내장 이미지면 비어 있다)
        vector<uint8> _bytes;
    };

    /** @brief PBR 머티리얼이 읽는 텍스처 칸입니다. 읽기 · 쓰기가 모두 이 열거를 돈다(칸을 더하면 `ModelImportMaterial.cpp` 의 표가 컴파일을 멈춘다). */
    ENUM()
    enum class PBRTextureSlot : uint8
    {
        Albedo,
        Normal,
        Orm, ///< glTF 배치(R 가림 · G 거칠기 · B 금속도)
        Emissive,
        Count,
    };

    /**
     * @struct ModelImportPBRMaterial
     * @brief 일반 glTF(VRM 아님)의 금속도 · 거칠기 머티리얼 하나입니다. 텍스처는 원본 이미지 바이트를 그대로 담는다(없으면 비어 있다).
     * @details 가림 텍스처가 금속도 · 거칠기 텍스처와 다른 이미지면 임포터가 한 장(ORM)으로 묶는다. glTF 는 두 텍스처를 따로 두는 것을 허락한다.
     */
    struct ModelImportPBRMaterial
    {
        string  _name;
        float4  _baseColor{ 1.0f, 1.0f, 1.0f, 1.0f };
        float32 _metallic{ 1.0f };
        float32 _roughness{ 1.0f };
        float32 _normalScale{ 1.0f };
        float32 _occlusionStrength{ 1.0f };
        float32 _alphaCutoff{ 0.5f };      ///< glTF alphaCutoff(명세 기본 0.5) — `_bAlphaCutoff` 일 때만 쓴다
        uint8   _bAlphaCutoff{ SW_FALSE }; ///< glTF alphaMode MASK(잎 · 꽃) — 머티리얼의 `alphaMode="Mask"`
        uint8   _bTwoSided{ SW_FALSE };    ///< glTF doubleSided — 머티리얼의 `cullMode="None"` · `twoSidedLighting`
        float3  _emissiveColor{};          ///< glTF emissiveFactor. 0 이 아니면 머티리얼의 `surfaceModel="Emissive"`
        float32 _emissiveStrength{ 1.0f }; ///< KHR_materials_emissive_strength
        uint8   _bPresent{ SW_FALSE };     ///< PBR 머티리얼을 읽었다
        /** @brief 칸마다의 원본 이미지입니다. */
        EnumArray<PBRTextureSlot, ModelImportTexture> _arrTexture;

        [[nodiscard]] bool isEmissive() const { return _emissiveColor._x > 0.0f || _emissiveColor._y > 0.0f || _emissiveColor._z > 0.0f; }
    };

    /**
     * @struct ModelImportResult
     * @brief glTF 하나를 읽은 결과 전부입니다. 스킨이 없는 모델은 메시만 있습니다.
     */
    struct ModelImportResult
    {
        MeshAssetData                 _mesh;
        Skeleton                      _skeleton;
        vector<ModelImportAttachment> _listAttachment;
        vector<ModelImportClip>       _listClip;
        /**
         * @brief 머티리얼 구간입니다(VRM, 또는 머티리얼이 여럿이고 그중 텍스처나 발광이 있는 일반 glTF). glTF 머티리얼 순서이며 삼각형이 없는 머티리얼은 빠집니다.
         *        구간이 없으면 비어 있습니다(머티리얼 하나 — `_pbrMaterial`, 또는 머티리얼 색을 정점에 구운 메시).
         */
        vector<ModelImportSection> _listSection;
        /** @brief VRM 이면 glTF 머티리얼마다의 툰 머티리얼입니다(glTF 순서). VRM 이 아니면 비어 있습니다. */
        vector<ToonMaterialDef> _listToonMaterial;
        /** @brief 구간으로 나누는 일반 glTF 이면 glTF 머티리얼마다의 PBR 머티리얼입니다(glTF 순서). 아니면 비어 있습니다. */
        vector<ModelImportPBRMaterial> _listPBRMaterial;
        /** @brief glTF 텍스처 번호에서 원본 이미지로의 대응입니다. 툰 구간 머티리얼이 쓰는 텍스처만 채워지고 나머지는 비어 있습니다. */
        vector<ModelImportTexture> _listTexture;
        /** @brief 구간 없는 일반 glTF 의 PBR 머티리얼입니다(텍스처나 발광이 있을 때). 임포트가 그 모델의 `<x>/materials/<y>/` 에 PBR 머티리얼로 쓴다. */
        ModelImportPBRMaterial _pbrMaterial;
        /** @brief 머티리얼이 지원하지 않는 VRM 키의 이름입니다. 값이 효과 없는 기본값이면 빠집니다. 임포트가 경고로 알립니다. */
        vector<string> _listIgnoredMaterialKey;
        /** @brief VRM 이면 humanoid 본 테이블 · 표정 · 스프링 본 · 1인칭 정보입니다(`VrmAvatarDef`). VRM 이 아니면 비어 있습니다. */
        VrmAvatarDef _avatar;
        /** @brief 아바타 정보에서 모르는 키와 옮기지 않는 값의 경로입니다. 임포트가 경고로 알립니다. */
        vector<string> _listIgnoredAvatarKey;
        uint8          _bSkinned{ SW_FALSE };
    };

    /**
     * @struct ModelImporter
     * @brief cgltf 로 glTF 를 읽어 엔진 공간 에셋으로 바꿉니다. 메시는 meshoptimizer 로 인덱스 순서를 최적화한 뒤 인덱스 없는 삼각형 목록(`MeshVertex`)으로 펼칩니다.
     * @details 정점에는 위치, 노멀(없으면 면 노멀), TEXCOORD_0(없으면 0), 색이 들어간다. 색은 머티리얼의 baseColorFactor 에 COLOR_0 (있으면)을 곱한 값이다.
     *          삼각형이 아닌 프리미티브는 경고하고 건너뛴다. 첫 baseColorTexture 의 이미지는 로그로만 알린다. 어떤 머티리얼을 쓸지는 게임이 고른다.
     *          씬 루트 목록에 부모가 있는 노드가 들어 있으면(표준 위반이며 UniGLTF 가 이렇게 내보낸다) 그 노드의 최상위 조상으로 바꾸고 경고한다.
     *
     *          스킨이 없는 모델은 기본 씬의 노드 계층에 월드 변환을 적용해 메시 하나로 합친다. 규칙의 `recenter` 는 합친 메시의 경계 상자를 기준으로 한다.
     *
     *          결과는 `Content/` 의 원본과 같은 콘텐츠 경로다. 아래 `<x>` 는 그 도메인 폴더다.
     *          스킨드 모델은 첫 스킨 하나만 쓴다. `<x>/models/<y>.mesh` 는 그 스킨을 쓰는 메시를 합친 바인드 포즈 메시이고, 정점마다 본 영향(JOINTS_0, WEIGHTS_0 각 4개)을 가진다.
     *          관절이 아닌 노드의 스킨 없는 메시는 루트 본에 가중치 1 로 묶어 합친다. 나머지 출력은 옆 폴더 `<x>/models/<y>/` 와 이 모델의 형식 폴더(`<x>/<형식>/<y>/`)에 쓴다.
     *          - `<x>/rigs/<y>/<이름>.skeleton.xml`: 본은 스킨의 관절이고 부모가 앞에 오도록 정렬한다. 관절 위에 있는 비관절 노드의 변환은 루트 본에 합친다. 역 바인드는 메시(`.mesh`)에 든다.
     *          - `parts/<노드>.mesh`: 관절 아래의 스킨 없는 메시이며 노드 로컬 공간이다. 부모 본과 로컬 변환은 스켈레톤 파일의 부착 테이블에 둔다.
     *          - `<이름>.animset.xml`: 클립 이름 → 파일 표다(`AnimationSet`). 클립 파일은 `<x>/animation/<y>/<클립 이름>.animclip` 이다. 애니메이션마다 관절별로 균일한 간격으로 다시 샘플링해
     *            규칙의 코덱으로 압축하고, 클립마다 압축률과 최대 오차를 로그로 보고한다.
     *          결과는 모델마다 제 것을 갖는다 — 내용이 같아도 다른 모델과 나누지 않고, 한 원본 안에서 결과 이름이 겹치면 덮지 않고 임포트가 진다.
     *          클립의 반복, 알림, 커브는 원본 옆의 부가 데이터 `<y>.clips.json` 이 정하며 원본 해시에 섞인다. 결과는 임포트할 때마다 지우고 다시 쓴다.
     *
     *          VRM 은 머티리얼에 MToon 값이 있다(0.x 는 `extensions.VRM`, 1.0 은 `VRMC_materials_mtoon`). 본 메시는 (머티리얼, 1인칭 가시성)마다 구간(`SECT`)을 갖고,
     *          툰 머티리얼 `<x>/materials/<y>/<머티리얼>.material` 을 쓰고, 그 머티리얼이 쓰는 내장 이미지를 `Content/<x>/raw/textures/<y>/<이미지>.png` 로 꺼낸다(`ModelImportMaterial`).
     *          humanoid 본 테이블 · 표정 · 스프링 본 · 1인칭은 본과 모프 타깃 이름으로 풀고, 표정 · 스프링 본은 옆 폴더의 얼굴 리그 · 후처리 리그로 쓴다.
     *          캐릭터 프리팹 `<y>.prefab.xml`(스켈레탈 메시 + 구간마다 `MeshSectionComponent` + 얼굴 리그 · 후처리 리그 컴포넌트)을 옆 폴더에 쓴다.
     *
     *          일반 glTF 도 머티리얼이 여럿이고 그중 텍스처나 발광이 있는 것이 있으면 머티리얼마다 구간이 되고 PBR 머티리얼 `<x>/materials/<y>/<머티리얼>.material` 과
     *          구간 프리팹 `<y>.prefab.xml`(주 메시 컴포넌트 + 구간마다 `MeshSectionComponent`)을 옆 폴더에 쓴다(`ModelImportMaterial::readSectionPBRMaterials`).
     */
    struct ModelImporter
    {
        /**
         * @brief 모델 원본(`raw/<도메인>/models/…`)과 임포트 결과(`<도메인>/models/…`)가 함께 쓰는 폴더 이름입니다(정체성 규칙 `AssetIdentity.json` 의 산출물 폴더).
         * @details 원본 확장자는 `AssetIdentityRules::isImportSource( kImportFolder, … )` 가 답한다.
         */
        static constexpr string_view kImportFolder = "models";

        /** @brief glTF 파일 하나를 메시, 스켈레톤, 부착 메시, 클립으로 읽습니다. 파일은 쓰지 않습니다. 규칙이나 부가 데이터가 잘못되었으면 false 입니다. */
        [[nodiscard]] static bool readModelAsset( const AbsolutePath& sourcePath, const ModelImportRule& rule, ModelImportResult& outResult, TaskSubsystem* pTaskManager = nullptr );

        /**
         * @brief glTF 파일 하나를 @p rule 로 `.mesh` 로 임포트합니다. 스킨드 모델이면 옆 폴더에도 씁니다.
         * @param assetPaths 산출물 경로를 에셋 id 로 바꿀 경로 상태 — 워커에서 불리므로 서비스를 찾지 않고 부른 쪽이 넘긴다.
         */
        [[nodiscard]] static bool importModel( const AssetPaths& assetPaths, const AbsolutePath& sourcePath, const ModelImportRule& rule, const AbsolutePath& outputPath, TaskSubsystem* pTaskManager = nullptr );
        /**
         * @brief 규칙의 몸 메시(`body_surface`)에서 스킨 · 체형 모프를 장비 메시 @p inoutMesh 로 옮깁니다(`BodySurfaceTransfer::transfer`).
         * @param key 모델 임포트의 굽기 단계 목록이 만든 키입니다(판 `BodySurfaceTransfer::kBakeVersion` 을 원본 해시에 섞는 목록).
         * @return 몸 메시를 읽지 못했거나 몸 표면에서 `body_surface_distance` 보다 먼 정점이 있으면 오류를 남기고 false 입니다(메시는 그대로).
         */
        [[nodiscard]] static bool transferBodySurface( const BakeStepKey<BodySurfaceTransfer>& key, string_view sourcePath, const ModelImportRule& rule, MeshAssetData& inoutMesh );

        /**
         * @brief 핫 리로드가 넘긴 파일 가운데 모델 원본을 임포트합니다. 원본 트리의 `models/` 아래 원본을 결과 트리 같은 자리의 `.mesh` 로 만듭니다.
         * @details 임포트한 `.mesh` 를 쓰면 다음 감시 이벤트로 들어오고, 메시 캐시가 그 즉시 다시 읽는다. 원본 트리의 `models/` 밖 원본은 경고만 한다.
         *          바뀐 원본만 임포트한다(`AssetImportPipeline::importSources`). 루트 전체의 대조는 `importAllModels`(`App --import-models`)가 한다.
         *          워커에서 불린다(`AssetHotReloadSubsystem` 의 임포트 잡) — UI 서브시스템을 건드리지 않고 공유 상태를 두지 않는다. 모델 원본은 임포트했든 경고만 했든 처리한 것이고 `.mesh` 는 처리하지 않은 것이다.
         */
        static void importChangedSources( AssetSourceBatch& batch );

        /**
         * @brief 원본 도메인(`Content/<x>/raw`)의 모든 `models/` 원본을 그 폴더의 `import.stamp` 와 대조합니다. @p mode 가 Apply 이면 어긋난 원본을 임포트합니다.
         * @details 절차는 `AssetImportPipeline::importAll` 을 따른다. 텍스처와 같은 스탬프 형식과 판정을 쓴다. 원본마다 @p config 에서 규칙을 고른다.
         *          @p assetPaths 는 워커의 임포트가 산출물을 에셋 id 로 바꿀 때 쓴다(부른 스레드가 찾아 넘긴다).
         */
        [[nodiscard]] static AssetImportSummary importAllModels( const AssetPaths& assetPaths, const AbsolutePath& contentRoot, const ModelImportConfig& config, WriteMode mode );
        /**
         * @brief 손으로 쓴 애니메이션 셋의 리타깃 줄(`<clip … retarget="…"/>`)이 가리키는 원본 클립을 프로필로 구워 `AnimationSet::makeRetargetedClipPath` 에 둡니다. 검사 모드는 빠진 것만 보고합니다.
         * @details 구운 클립은 모델 가져오기 산출물(`models/`)이다 — 언리얼 리타깃 배치가 만든 애니메이션 시퀀스와 같은 자리. 원본은 위에서 가져온 클립이다. 원본 클립 둘이 같은 자리에 구우면 문제로 낸다.
         */
        static void bakeRetargetedClips( const AssetPaths& assetPaths, const AbsolutePath& contentRoot, WriteMode mode, AssetImportSummary& inoutSummary );

        /** @brief 콘텐츠 루트 @p contentRoot 기준 원본 경로의 메시 경로를 만듭니다(`Content/<x>/raw/models/<y>.glb` → `Content/<x>/resource/models/<y>.mesh`). 원본 트리의 `models/` 아래가 아니면 빈 경로입니다. */
        static AbsolutePath makeImportedModelPath( const AbsolutePath& contentRoot, const AbsolutePath& rawModelPath );
        /** @brief 임포트된 메시 경로의 옆 폴더를 만듭니다(`<x>/models/<y>.mesh` → `<x>/models/<y>`). 스킨드 모델의 나머지 출력이 이 폴더에 들어갑니다. */
        static AbsolutePath makeImportedSideFolder( const AbsolutePath& importedMeshPath );
        /**
         * @brief 옆 폴더가 @p sideFolder(`<x>/models/<y>`)인 모델의 접미사 @p outputSuffix 산출물을 두는 폴더(`<x>/animation/<y>` · `<x>/materials/<y>` · `<x>/rigs/<y>`)입니다.
         * @details 종류마다의 폴더는 정체성 규칙(`AssetImportedFolder::_listFormatFolder`)이 정한다. 규칙에 없는 접미사면 옆 폴더, 콘텐츠 뿌리나 `models/` 밖이면 옆 폴더 안의 그 이름 폴더다.
         */
        static AbsolutePath makeImportedFormatFolder( const AbsolutePath& sideFolder, string_view outputSuffix );
        /** @brief 옆 폴더가 @p sideFolder 인 모델의 스켈레톤 자리(`<x>/rigs/<y>/<@p stem>.skeleton.xml`)입니다. */
        static AbsolutePath makeImportedSkeletonPath( const AbsolutePath& sideFolder, string_view stem );
        /**
         * @brief 이 임포트의 산출물 @p outputPath 의 에셋 id 이고, 원본 `.meta` 가 정하는 그 GUID 를 색인에 올립니다(`AssetIndex::record`).
         * @details 산출물끼리의 참조(프리팹 · 애니메이션 셋 · 부착 메시)는 색인에 GUID 가 있을 때만 GUID 로 적힌다. 파일 감시가 올려 주기를 기다리면 새 모델의 첫 임포트만 경로로 적혔다.
         *          곁에 `.meta` 가 없는 원본은 정체성이 없어 경로로 남는다(`.meta` 가 생기면 원본 해시가 달라져 다시 임포트한다).
         */
        [[nodiscard]] static string recordOutputIdentity( const AssetPaths& assetPaths, const AbsolutePath& outputPath );
        /**
         * @brief 옆 폴더와 형식 폴더(클립 · 머티리얼 · 리그)의 파일 가운데 이 모델이 쓴 것을 경로 순으로 모읍니다 — 옆 폴더 아래에 결과를 두는 다른 원본(`<y>.glb` 의 `<y>/` 아래 `<y>/z.glb`)의 결과는 뺍니다.
         * @details 옆 폴더를 통째로 자기 것으로 보면 `<y>.glb` 만 다시 임포트할 때 `z` 의 결과를 지우고, `z` 를 임포트할 때마다 `<y>` 가 어긋난 것으로 보였다.
         * @return 옆 폴더나 원본 쪽 자취를 끝까지 훑지 못하면 false 입니다(목록은 읽은 데까지). 부른 쪽은 그 목록으로 지우거나 "다 있다" 고 답하지 않는다.
         */
        [[nodiscard]] static bool collectSideFiles( const AbsolutePath& importedMeshPath, vector<AbsolutePath>& outListPath );
        /** @brief 원본 경로에서 부가 데이터 경로를 만듭니다(`<y>.glb` → `<y>.clips.json`). */
        static AbsolutePath makeClipDataPath( const AbsolutePath& sourcePath );

        /**
         * @brief 원본 바이트, 부가 데이터, 적용한 규칙, 임포터 버전을 섞어 FNV-1a 64 해시를 계산합니다. `.gltf` 이면 그것이 가리키는 외부 버퍼 파일도 포함합니다. 읽지 못하면 0 입니다.
         * @param input 원본마다 같은 재료입니다(`ModelImportHashInput::collect` — 한 실행에 한 번 읽는다).
         * @param outInput 해시에 섞은 입력을 더합니다(입력 기록) — 곁 파일(부가 데이터 · 외부 버퍼 · 텍스처 원본 폴더 밖 이미지)은 경로, 몸 메시(`_bodySurface`)는 GUID 참조다.
         */
        static uint64 computeSourceHash( const AbsolutePath& sourcePath, const ModelImportRule& rule, const ModelImportHashInput& input, AssetImportInputList& outInput );
        /** @brief 머티리얼이 읽는 이 모델의 꺼낸 이미지 원본과 그 서술이 모두 있으면 true 입니다(`IAssetSourceImporter::hasAllOutputs`). */
        [[nodiscard]] static bool hasAllOutputs( const AbsolutePath& importedMeshPath );
        /**
         * @brief 모델 원본을 @p oldSourcePath 에서 @p newSourcePath 로 옮길 때 함께 옮길 꺼낸 이미지와 그 `.meta` 의 (옛 자리, 새 자리)를 @p outListMove 끝에 더합니다. 같은 폴더의 손 텍스처는 뺍니다.
         * @details 두면 다음 임포트가 새 경로에 새 GUID 로 다시 꺼내 손 데이터의 DDS 참조가 끊긴다. 옮긴 `.meta` 의 GUID 는 부른 쪽이 새 에셋 id 에서 다시 짓는다(`AssetImportPipeline::isExtractedSource` 의 표지).
         * @return 이미지 폴더를 훑지 못하면 false 입니다. 모델 원본이 아니거나 이미지 폴더가 그대로면 더할 것이 없다(true).
         */
        [[nodiscard]] static bool collectImageMoves( const AbsolutePath& oldSourcePath, const AbsolutePath& newSourcePath, vector<pair<AbsolutePath, AbsolutePath>>& outListMove );
        /** @brief 결과 파일(`.mesh` · `.fracture` · 옆 폴더와 형식 폴더의 파일 · 꺼낸 이미지 원본)을 모읍니다(결과 해시 · DDC 덩어리 · 고아 거두기). */
        static void collectImportedFiles( const AbsolutePath& importedMeshPath, vector<AbsolutePath>& outListPath );
    };
} // namespace sw::editor
