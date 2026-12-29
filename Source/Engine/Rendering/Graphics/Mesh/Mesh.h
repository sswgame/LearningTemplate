/**
 * @file Mesh.h
 * @brief CPU 메시 데이터를 정의합니다. 씬 지오메트리용이며 RHI 데모용이 아닙니다.
 * @details GPU 정점 · 인덱스 버퍼는 렌더 쪽 프록시 `MeshRenderData`(렌더러 · 업로드 큐만 include)가 든다 — 게임이 보는 이 헤더는 RHI 헤더를 include 하지 않는다
 *          (언리얼 `UStaticMesh` ↔ `FStaticMeshRenderData`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/PassKey.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/IdentityToken.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Rendering/Graphics/Mesh/MeshVertex.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    struct AABB; // 값은 Core/Math/AABB.h — 경계 상자를 구하는 쪽이 include 한다
    struct MeshVertexAnimation;
    class MeshRenderData;

    /**
     * @struct MeshSkinVertex
     * @brief 스킨드 메시 정점 하나의 본 영향(본 번호 4개와 가중치 4개)입니다. 가중치 합은 1이고, 쓰지 않는 슬롯의 가중치는 0입니다.
     * @details 본 번호는 메시가 따르는 스켈레톤의 본 순서다(`Skeleton`). `Mesh` 가 정점과 같은 순서, 같은 길이로 가지고 있다.
     */
    struct MeshSkinVertex
    {
        uint16  _arrJoint[4]{ 0, 0, 0, 0 };
        float32 _arrWeight[4]{ 1.0f, 0.0f, 0.0f, 0.0f };
    };

    /**
     * @struct MeshSkinBinding
     * @brief 메시가 스켈레톤에 묶인 방식입니다 — 본마다 역 바인드(스킨 팔레트 = 역 바인드 * 모델 공간)와, 메시가 저작된 본 배치의 지문입니다.
     * @details 역 바인드는 메시의 값이다(언리얼 Skeletal Mesh 의 Ref Skeleton · 유니티 `Mesh.bindposes`). 그래서 스켈레톤 한 벌을 비율이 다른 메시가 나눠 쓰고,
     *          메시 한 벌을 비율이 다른 스켈레톤 변형에 그릴 수 있다. 본 수는 이 목록의 길이이고, 스켈레톤보다 짧으면 앞쪽 본만 쓴다(변형이 뒤에 붙인 본).
     */
    struct SW_API MeshSkinBinding
    {
        /** @brief 본 배치를 따지지 않는 메시입니다(강체 사본 · 파괴 조각처럼 코드가 지은 것) — 본 수만 맞으면 어느 스켈레톤에도 걸린다. */
        static constexpr uint64 kAnyLayout = 0;

        vector<float4x4> _listInverseBind;
        /** @brief 메시가 저작된 스켈레톤의 앞 `getBoneCount` 개 본 배치 지문입니다(`Skeleton::getHierarchyHash`). */
        uint64 _layoutHash{ kAnyLayout };

        /** @brief 본 수입니다. 0 이면 스킨이 없습니다. */
        uint32 getBoneCount() const { return static_cast<uint32>( _listInverseBind.size() ); }
        /** @brief 정점 @p vertexCount 개에 본 영향 @p skinVertexCount 개가 붙은 스킨이면 true 입니다(본이 있고 길이가 같다). `Mesh` · `MeshAssetData` 의 `hasSkin` 규칙 한 곳입니다. */
        bool hasSkinFor( size_t skinVertexCount, size_t vertexCount ) const { return getBoneCount() > 0 && skinVertexCount == vertexCount; }
        /** @brief 단위 역 바인드 @p boneCount 개짜리 묶음입니다(정점이 이미 각 본의 공간에 있는 메시). */
        static MeshSkinBinding makeIdentity( uint32 boneCount ) { return MeshSkinBinding{ vector<float4x4>( boneCount, float4x4::Identity ), kAnyLayout }; }
        /** @brief 한 팔레트로 함께 그릴 수 있으면 true 입니다 — 본 수와 역 바인드가 허용 오차 안이고 본 배치가 같습니다(`kAnyLayout` 은 어느 배치와도 맞습니다). */
        bool matches( const MeshSkinBinding& other ) const;
        /**
         * @brief @p listSkin 정점을 이 묶음의 팔레트로 그려도 같은 그림이면 true 입니다 — 본 수와 배치가 같고 정점이 쓰는 본의 역 바인드가 허용 오차 안입니다.
         * @details 쓰지 않는 본의 차이는 그림에 닿지 않는다. 부품 파일마다 저작 때 안 쓰는 본의 자세가 다른 캐릭터 팩(머리카락과 몸)이 있다.
         */
        bool matchesForVertices( const MeshSkinBinding& other, const vector<MeshSkinVertex>& listSkin ) const;
        /** @brief 본 수와 배치가 같으면 true 입니다. 같으면 정점을 옮겨(`makeRebindMatrices`) 한 팔레트로 그릴 수 있습니다. */
        bool hasSameLayout( const MeshSkinBinding& other ) const;
        /**
         * @brief 이 묶음의 정점을 @p target 의 바인드 자세로 옮기는 본마다의 행렬입니다. 본 수가 다르면 오류입니다(짧은 쪽 밖을 읽게 된다).
         * @details 언리얼의 스켈레탈 메시 병합이 기준 자세를 맞추는 일과 같다. 본 하나에만 묶인 정점은 어느 자세에서든 정확하고, 여러 본에 걸친 정점은 가중 평균이라 자세가 바인드에서 멀수록 근사다.
         */
        [[nodiscard]] expected<vector<float4x4>> makeRebindMatrices( const MeshSkinBinding& target ) const;
        /**
         * @brief @p inoutVertex 의 위치와 노멀을 본마다의 행렬 @p listMatrix 로 옮깁니다(선형 블렌드 — 가중치 합으로 나눈다). 목록 밖 본은 건너뛴다.
         * @details 행렬이 스킨 팔레트(`SkeletalMeshComponent::getSkinPalette`)면 CPU 스키닝(GPU 스키닝 컴퓨트와 같은 행렬 — 듀얼 쿼터니언 방식이면 근사)이고,
         *          `makeRebindMatrices` 면 다른 바인드 자세로 옮기기다. CPU 스키닝 한 벌 — 절단 조각 · 병합 · 편집기 표면 집기가 같이 쓴다.
         */
        static void skinVertex( const vector<float4x4>& listMatrix, const MeshSkinVertex& skin, MeshVertex& inoutVertex );

    private:
        /** @brief 본 하나의 역 바인드가 허용 오차 안이면 true 입니다. 본 수가 같아야 합니다. */
        bool hasSameBone( const MeshSkinBinding& other, size_t boneIndex ) const;
    };

    /**
     * @struct MeshMorphDelta
     * @brief 모프 타깃 하나가 정점 하나를 옮기는 양(위치와 노멀 차이)입니다. 가중치가 1이면 레스트에 차이를 더한 값이 됩니다.
     */
    struct MeshMorphDelta
    {
        uint32 _vertexIndex{ 0 };
        float3 _position{};
        float3 _normal{};
    };

    /**
     * @enum MeshViewVisibility
     * @brief 구간이 1인칭 · 3인칭 시점에서 보이는지입니다(VRM firstPerson 의 meshAnnotations). 값은 `.mesh` 의 `SECT` 덩어리에 그대로 들어갑니다(차례가 값이다 — 새 열거자는 `Count` 앞에 잇는다).
     */
    ENUM()
    enum class MeshViewVisibility : uint8
    {
        Both = 0,        ///< 두 시점 모두 보인다
        ThirdPersonOnly, ///< 3인칭에서만 보인다(1인칭 카메라에 머리 · 머리카락이 걸리지 않게)
        FirstPersonOnly, ///< 1인칭에서만 보인다
        Count,
    };

    /**
     * @struct MeshSection
     * @brief 메시의 구간 하나입니다 — 인덱스 범위(삼각형 단위라 3 의 배수)와 이름, 시점 가시성입니다.
     * @details 머티리얼은 구간마다 다르다. 구간을 그리는 컴포넌트(`MeshComponent::_sectionName`)가 머티리얼을 갖고, 같은 메시 객체를 나눠 써서 스킨 · 모프 결과도
     *          한 벌이다(언리얼 Skeletal Mesh 의 Section, 유니티 Mesh 의 SubMesh 에 해당한다). 구간이 없는 메시는 전체가 구간 하나다.
     */
    struct MeshSection
    {
        hashed_string      _name;
        uint32             _firstIndex{ 0 };
        uint32             _indexCount{ 0 };
        MeshViewVisibility _personVisibility{ MeshViewVisibility::Both };
        hashed_string      _sourceMaterial{}; ///< 원본 파일의 날 머티리얼 이름(임포트가 적는다 — 구간 이름이 어느 머티리얼에서 왔는지)
        hashed_string      _sourceNode{};     ///< 원본 파일에서 이 구간의 첫 삼각형이 온 메시(노드) 이름

        /** @brief 날 이름(머티리얼 · 노드)이 있으면 true 입니다(옛 임포트는 없다). */
        bool hasSourceNames() const { return _sourceMaterial.empty() == false; }
    };

    /** @brief LOD 단계 안에서 구간 하나의 인덱스 범위입니다(구간 순서는 LOD 0 의 `Mesh::getSections` 와 같다 — 언리얼 스켈레탈 메시의 LOD 마다 섹션 목록). */
    struct MeshLODSectionRange
    {
        uint32 _firstIndex{ 0 };
        uint32 _indexCount{ 0 };
    };

    /**
     * @struct MeshLODLevel
     * @brief 메시의 낮은 상세 단계(LOD 1 이상) 하나의 저작 형태입니다. 그 단계의 고유 정점 · 인덱스(번호는 이 단계 정점 안)와 단순화 오차를 담습니다.
     * @details 오차는 원본 표면에서 가장 멀리 벗어난 거리(메시 공간 단위)로, meshopt 의 상대 오차에 `meshopt_simplifyScale` 을 곱한 값이다. 런타임은 이 오차가 화면에서
     *          허용 픽셀 이하인 가장 거친 단계를 그린다(`MeshLODSubsystem` · `gpu_cull.hlsl`). 모델 임포트가 단순화로 만들고(`ModelImporter`) `.mesh` 의 `LODS` 덩어리에 싣는다.
     */
    struct MeshLODLevel
    {
        vector<MeshVertex> _listVertex;
        vector<uint32>     _listIndex;
        float32            _error{ 0.0f };
        /** @brief 단순화 굽기(`ModelImportGeometry::tryMakeLODLevels`)의 판입니다. LOD 규칙이 있는 모델의 원본 해시에만 섞인다(`BakeStepList::mixVersions`). */
        static constexpr uint32 kBakeVersion = 0;
        /// @brief 스킨드 메시의 단계면 정점마다의 본 영향(`_listVertex` 와 길이가 같다). 스킨 없는 메시의 단계는 비어 있다. `.mesh` 의 `LSKN` 덩어리에 싣는다.
        vector<MeshSkinVertex> _listSkinVertex{};
        /// @brief 구간 있는 메시의 단계면 구간마다 이 단계 인덱스(`_listIndex`) 안의 범위(LOD 0 구간 순서). 구간 없는 메시는 비어 있다.
        vector<MeshLODSectionRange> _listSectionRange{};
    };

    struct MeshAssetData;
    template <typename TStage>
    class BakeStepKey; // Engine/Data/Asset/BakeStepList.h

    /**
     * @struct MeshImpostorSurface
     * @brief 임포스터 굽기(`MeshImpostor::bake`)가 읽는 구간 하나의 표면입니다(구간 순서는 `MeshAssetData::_listSection`, 구간이 없으면 하나). 알베도 = 텍스처 × 기본 색 × 정점 색입니다.
     */
    struct MeshImpostorSurface
    {
        float4        _baseColor{ 1.0f, 1.0f, 1.0f, 1.0f }; ///< 선형 색
        vector<uint8> _listTexel{};                         ///< sRGB RGBA8 텍셀(행 우선, 위 행부터). 비면 텍스처 없이 기본 색 × 정점 색이다
        uint32        _width{ 0 };
        uint32        _height{ 0 };
        float32       _alphaCutoff{ 0.0f }; ///< 0 보다 크면 알파가 이보다 작은 픽셀을 굽지 않는다(잎 카드)
    };

    class MaterialInstance;
    class Mesh;

    /**
     * @struct MeshImpostorAtlas
     * @brief 구운 아틀라스 두 장입니다(한 변 `_size` 텍셀, RGBA8 행 우선). 프레임 (x, y) 는 (x × 해상도, y × 해상도) 에서 시작하는 칸이다.
     * @details 알베도는 sRGB rgb + 덮임 a(0 빈 곳 · 255 표면), 노멀 · 깊이는 메시 공간 노멀 × 0.5 + 0.5 의 rgb + 깊이 a(0 이 카메라 쪽 구 끝, 255 가 먼 끝).
     *          빈 텍셀의 rgb 는 이웃 표면 값으로 채운다(밉 · 쌍선형이 검은 테두리를 끌어오지 않게). 노멀 밉은 정규화하지 않은 평균이라 길이가 잎 노멀의 갈림을 나른다.
     */
    struct MeshImpostorAtlas
    {
        uint32        _size{ 0 };
        vector<uint8> _listAlbedo{};
        vector<uint8> _listNormalDepth{};
    };

    /**
     * @struct MeshImpostor
     * @brief 메시의 팔면체 임포스터(octahedral impostor) 한 벌의 서술입니다(`.mesh` 의 `IMPO` 덩어리). 메시를 위쪽 반구의 여러 방향에서 직교로 찍은 그림(알베도 · 노멀 · 깊이)을
     *        아틀라스에 두고, 먼 거리에서는 카메라를 보는 쿼드 하나에 시선에 가까운 세 프레임을 섞어 그린다. 메시 LOD 사슬의 마지막 단계다(`FoliageComponent` 가 먼 셀에서 바꿔 그린다).
     * @details 방향은 위쪽 반구 팔면체 사상으로 [0, 1]² 에 펴고, 프레임 N × N 은 그 격자의 꼭짓점(uv = i / (N - 1))이다. 시선 방향이 든 격자 칸의 삼각형 하나(꼭짓점 셋)와
     *          무게 중심 좌표가 섞는 세 프레임과 무게다(Ryan Brucks 의 octahedral impostor 공개 설명 · 언리얼 Impostor Baker 문서와 같은 방식, 클린룸).
     *          굽기는 쿠킹(모델 임포트, `ModelImporter`)이 CPU 래스터로 한다(`bake`). 아틀라스 텍스처는 메시 옆 폴더의 DDS 두 장이다.
     *          사상 · 프레임 축 · 고르기 식은 셰이더(`impostor.hlsl`)와 같은 파일 `impostor_math.hlsli` 를 컴파일한다.
     */
    struct SW_API MeshImpostor
    {
        uint32  _framesPerAxis{ 0 };   ///< 한 축 프레임 수(짝수 — 꼭대기 바로 위 프레임이 없어 프레임 축이 늘 정해진다). 0 이면 임포스터가 없다
        uint32  _frameResolution{ 0 }; ///< 프레임 한 변 텍셀 수(2 의 거듭제곱)
        float3  _center{};             ///< 메시 공간 경계 구 중심(`Mesh::getLocalBoundsCenter` 와 같은 상자 중심)
        float32 _radius{ 0.0f };       ///< 경계 구 반지름(쿼드 반 변)

        /** @brief 한 축 프레임 수의 범위입니다. */
        static constexpr uint32 kMinFramesPerAxis = 4;
        static constexpr uint32 kMaxFramesPerAxis = 32;
        /** @brief 프레임 해상도의 범위입니다. */
        static constexpr uint32 kMinFrameResolution = 16;
        static constexpr uint32 kMaxFrameResolution = 512;
        /** @brief 아틀라스 한 변의 상한입니다(모바일 · 웹 텍스처 하한과 CPU 굽기 메모리). */
        static constexpr uint32 kMaxAtlasSize = 4096;
        /** @brief 밉 사슬을 멈추는 프레임 한 변입니다(더 작으면 이웃 프레임이 섞인다). */
        static constexpr uint32 kMinMipFrameResolution = 4;
        /** @brief 굽기 식의 판입니다. 임포스터 규칙이 있는 모델의 원본 해시에만 섞인다(`BakeStepList::mixVersions`). */
        static constexpr uint32 kBakeVersion = 0;

        /** @brief 칸이 위 범위(짝수 프레임 수 · 2 의 거듭제곱 해상도 · 아틀라스 상한 · 양의 반지름) 안이면 true 입니다. */
        [[nodiscard]] bool isValid() const;
        /** @brief 아틀라스 한 변 텍셀 수입니다. */
        uint32 getAtlasSize() const { return _framesPerAxis * _frameResolution; }
        /** @brief 아틀라스 밉 수입니다(프레임 한 변이 `kMinMipFrameResolution` 이 될 때까지). */
        uint32 getMipCount() const;

        /** @brief 방향(@p direction, y 가 위, 아래 반구는 수평으로 누른다)을 위쪽 반구 팔면체 사상으로 [0, 1]² 에 폅니다. */
        [[nodiscard]] static float2 encodeHemisphereOctahedral( const float3& direction );
        /** @brief `encodeHemisphereOctahedral` 의 역입니다(단위 벡터). */
        [[nodiscard]] static float3 decodeHemisphereOctahedral( const float2& uv );
        /**
         * @brief 프레임 방향(물체에서 카메라 쪽)의 그림 축입니다. 오른쪽 = normalize( (0, 1, 0) × 방향 ), 위 = 방향 × 오른쪽. 방향이 거의 수직이면 오른쪽은 +X 다.
         * @details 굽기의 픽셀 (x, y) 는 중심 + 오른쪽 × sx × 반지름 + 위 × sy × 반지름(sx · sy 는 [-1, 1], y 는 위가 +)이고, 셰이더가 같은 축으로 UV 를 낸다.
         */
        static void makeFrameBasis( const float3& direction, float3& outRight, float3& outUp );
        /** @brief 프레임 (@p frameX, @p frameY) 의 방향입니다(격자 꼭짓점 uv = 번호 / (N - 1)). */
        [[nodiscard]] float3 computeFrameDirection( uint32 frameX, uint32 frameY ) const;

        /** @brief 시선에 가까운 세 프레임과 무게입니다(무게 합 1). */
        struct FrameBlend
        {
            uint32  _arrFrameX[3]{};
            uint32  _arrFrameY[3]{};
            float32 _arrWeight[3]{};
        };
        /**
         * @brief 메시 공간 시선 방향(물체에서 카메라 쪽) @p localViewDirection 에 섞을 세 프레임입니다. 방향이 든 격자 칸을 대각선으로 나눈 삼각형의 꼭짓점 셋과 무게 중심 좌표다.
         * @details 방향이 프레임 방향과 같으면 그 프레임의 무게가 1 이다.         */
        [[nodiscard]] FrameBlend selectFrames( const float3& localViewDirection ) const;

        /**
         * @brief @p data 의 LOD 0 을 프레임 N × N 으로 굽습니다(CPU 래스터, 깊이 시험, 표면 알파 컷오프). 경계 구는 정점 상자 중심과 그 중심에서 가장 먼 정점이다.
         * @param key 임포터의 굽기 단계 목록이 만든 키입니다(`BakeStepList::makeKey`). 판을 원본 해시에 섞는 목록 밖에서는 부를 수 없다.
         * @param listSurface 구간마다 표면 하나(구간이 없으면 하나). 수가 맞지 않으면 오류다.
         * @return 칸 범위가 틀렸거나 정점 · 인덱스가 없거나 표면 수가 맞지 않으면 오류를 남기고 false 입니다.
         */
        [[nodiscard]] static bool bake( const BakeStepKey<MeshImpostor>& key, const MeshAssetData& data, const vector<MeshImpostorSurface>& listSurface, uint32 framesPerAxis, uint32 frameResolution, MeshImpostor& outImpostor,
                                        MeshImpostorAtlas& outAtlas );
        /**
         * @brief 아틀라스를 밉 사슬이 든 DDS 두 장으로 씁니다(알베도 `R8G8B8A8_UNORM_SRGB`, 노멀 · 깊이 `R8G8B8A8_UNORM`). 밉은 프레임 안에서만 줄인다(이웃 프레임이 섞이지 않게).
         * @return 쓰기에 실패하면 false 입니다.
         */
        [[nodiscard]] bool writeAtlasTextures( const MeshImpostorAtlas& atlas, const AbsolutePath& albedoPath, const AbsolutePath& normalDepthPath ) const;
        /**
         * @brief 아틀라스 한 장의 RGBA8 밉 사슬입니다(밉 0 부터 `getMipCount` 장, 밉마다 한 변이 절반). @p bAlbedo 가 true 면 알베도, false 면 노멀 · 깊이다.
         * @details `writeAtlasTextures` 와 쿠킹 변형(ASTC · ETC2, `ModelImporter`)이 같은 밉을 인코딩한다. 일반 밉 필터로 다시 만들면 작은 밉에서 이웃 프레임이 섞인다.
         * @return 칸이 범위 밖이거나 아틀라스 크기가 맞지 않으면 빈 목록입니다.
         */
        [[nodiscard]] vector<vector<uint8>> makeAtlasMipChain( const MeshImpostorAtlas& atlas, bool bAlbedo ) const;

        /** @brief 메시 경로 @p meshPath(`<폴더>/<이름>.mesh`)의 알베도 아틀라스 경로입니다(`<폴더>/<이름>/<이름>.impostor_albedo.dds` — 임포트 옆 폴더). */
        static string makeAlbedoPath( string_view meshPath );
        /** @brief 노멀 · 깊이 아틀라스 경로입니다(`<폴더>/<이름>/<이름>.impostor_normal.dds`). */
        static string makeNormalDepthPath( string_view meshPath );

        /**
         * @brief 그릴 때 쓰는 카드 메시를 만듭니다. 꼭짓점 넷은 경계 구 상자의 모서리라 컬링 상자가 구를 덮는다 — 셰이더(impostor.hlsl)는 x · y 부호만 읽고 판을 카메라로 세운다.
         * @details 메시마다 하나다(구 중심 · 반지름이 메시마다 다르다). 절차 메시라 원본 파일이 없어 CPU 정점을 쥔다(`MeshCPUAccess::Keep`). 지오메트리를 못 만들면 nullptr 입니다.
         */
        [[nodiscard]] shared_ptr<Mesh> createCard() const;
        /** @brief 임포스터 머티리얼 인스턴스 @p material 에 경계 구 · 프레임 격자 · 곱할 색(선형) · 메시 @p meshPath 의 아틀라스 두 장을 싣습니다. */
        void applyMaterialParameters( MaterialInstance& material, string_view meshPath, const float4& linearTint ) const;
        /**
         * @brief 화면 크기 @p screenSize(`LODView::computeScreenSize`)로 임포스터를 그릴지 고릅니다(언리얼 · 유니티의 화면 크기 LOD).
         * @details @p threshold 보다 작으면 임포스터다. 메시로 돌아오려면 `threshold * (1 + hysteresis)` 를 넘어야 한다. 화면 크기 0(절두체 밖)은 지금 상태를 둔다 —
         *          화면 밖에서 바꾸면 그림자만 모양이 바뀐다. @p threshold 가 0 이하면 끈 것이다.
         */
        [[nodiscard]] static bool selectByScreenSize( bool bShowingImpostor, float32 screenSize, float32 threshold, float32 hysteresis );
    };

    /**
     * @struct MeshLOD
     * @brief 그릴 흐름 안에서 LOD 단계 하나의 범위입니다. 정점 흐름은 LOD 0(`MeshCPUView::getVertices`) 뒤에 낮은 단계 정점(`MeshCPUView::getLODVertices`)이,
     *        인덱스 흐름은 LOD 0(`Mesh::getIndices`) 뒤에 낮은 단계 인덱스(`Mesh::getLODIndices` — 값은 정점 흐름 번호)가 이어진 것입니다.
     */
    struct MeshLOD
    {
        uint32                      _firstIndex{ 0 };
        uint32                      _indexCount{ 0 };
        uint32                      _firstVertex{ 0 }; ///< 이 단계 정점의 정점 흐름 안 시작(스키닝 · 미리보기가 센다)
        uint32                      _vertexCount{ 0 };
        float32                     _error{ 0.0f };      ///< 이 단계의 단순화 오차(메시 공간 단위, `MeshLODLevel::_error`)
        vector<MeshLODSectionRange> _listSectionRange{}; ///< 구간마다 그릴 인덱스 흐름 안의 범위(LOD 0 구간 순서). 구간 없는 메시는 비어 있다
        /** @brief 이 단계 정점이 가중치를 준 관절(스킨 뼈 번호, 오름차순)입니다. 스킨 없는 메시는 비어 있다. 본 LOD 마스크를 짓는 유닛이 정점을 다시 훑지 않는다. */
        vector<uint16> _listJoint{};

        /** @brief 구간 @p sectionIndex(`Mesh::findSectionIndex`)의 이 단계 범위입니다. 이 단계에 그 구간의 범위가 없으면 nullptr 입니다. 범위를 읽는 곳은 모두 이 함수를 지난다. */
        const MeshLODSectionRange* findSectionRange( uint32 sectionIndex ) const { return sectionIndex < _listSectionRange.size() ? &_listSectionRange[sectionIndex] : nullptr; }
    };

    /**
     * @struct MeshMorphTarget
     * @brief 이름이 붙은 모프 타깃(블렌드 셰이프)입니다. 움직이는 정점만 담습니다(얼굴 타깃은 메시의 작은 일부만 옮깁니다).
     */
    struct MeshMorphTarget
    {
        hashed_string          _name;
        vector<MeshMorphDelta> _listDelta;
    };

    class Mesh;

    /**
     * @struct MeshDynamicVertices
     * @brief 동적 메시의 한 번 갱신분입니다(정점과 경계). 만든 뒤 바꾸지 않습니다 — 게임 스레드가 새 벌을 만들어 바꿔 끼우고, 렌더 스냅샷이 그때의 벌을 붙들어 그립니다.
     */
    struct MeshDynamicVertices
    {
        vector<MeshVertex> _listVertex;
        float3             _boundsCenter{};
        float3             _boundsMin{};
        float3             _boundsMax{};
        float32            _boundingRadius{ 0.0f };
    };

    /**
     * @enum MeshCPUAccess
     * @brief 메시의 CPU 정점을 GPU 업로드 뒤에도 쥐는가입니다(언리얼 `bAllowCPUAccess` · 유니티 Read/Write 자리). 만들거나 요청하는 쪽이 정합니다(`Mesh::create` · `MeshCache::request` — 기본값이 없다). CPU 정점을 읽는 길은 `MeshCPUView` 하나이고 `Keep` 메시에서만 얻는다.
     * @details 같은 파일의 요청이 갈리면 `Keep` 이 이긴다. 이미 놓은 메시에 `Keep` 요청이 오면 파일을 다시 읽어 되돌린다(`Mesh::retainCPUVertices`). 한 번 `Keep` 이 된 메시는 끝까지 쥔다.
     */
    ENUM()
    enum class MeshCPUAccess : uint8
    {
        Keep,               ///< CPU 정점을 쥔다 — 절차 메시(되읽을 파일이 없다) · 조립 · 베이크 · 내비 · 에디터 픽킹의 원본. 스킨 · 모프가 있는 메시는 저절로 이것이다(휴지 자세를 CPU 정점에서 올린다)
        ReleaseAfterUpload, ///< 그리기만 하는 파일 메시 — GPU 에 올린 뒤 CPU 정점을 놓고, 장치가 바뀌면 파일을 다시 읽어 올린다
    };

    /**
     * @class MeshCPUView
     * @brief 메시의 CPU 정점을 읽는 접근 토큰입니다 — `Mesh::getCPUView` 만 만든다. CPU 정점(LOD 0 · 낮은 단계)을 읽는 길은 이것 하나다(R-15).
     * @details `Keep` 이 아닌 메시에서 받은 토큰은 아직 놓기 전이어도 빈 배열을 돌려준다(`getCPUView` 가 오류를 남겼다) — 놓인 정점을 조용히 읽는 길도, 놓는 때에 기대는 길도 없다.
     *          토큰은 메시를 소유하지 않는다 — 그 자리에서 쓰고 들고 다니지 않는다(돌려준 배열의 수명은 메시와 같다).
     */
    class SW_API MeshCPUView final
    {
    public:
        /** @brief CPU 고유 정점(LOD 0)입니다. GPU 업로드 뒤에도 원본이 남아 있다(`MeshCPUAccess::Keep`). */
        const vector<MeshVertex>& getVertices() const;
        /**
         * @brief 지금 모양의 LOD 0 정점입니다(피킹 · 내비). 게임 스레드만 부른다 — 동적 메시(`Mesh::setDynamicVertices`)에서는 갈아 끼우는 벌을 읽는다.
         *        동적이 아니면 `getVertices` 와 같다. `getVertices` 는 동적 메시에서도 처음 정점(GPU 모프의 레스트)이라 어느 스레드에서나 읽는다.
         */
        const vector<MeshVertex>& getCurrentVertices() const;
        /** @brief LOD 1 이상의 CPU 정점을 단계 순서로 이은 것입니다. GPU 업로드가 LOD 0 뒤에 붙인다. */
        const vector<MeshVertex>& getLODVertices() const;
        /** @brief CPU 정점을 읽을 수 있으면(메시가 `Keep`) true 입니다. */
        bool isAvailable() const { return _pMesh != nullptr; }

    private:
        friend class Mesh;
        explicit MeshCPUView( const Mesh* pMesh )
            : _pMesh{ pMesh }
        {
        }

    private:
        const Mesh* _pMesh; ///< `Keep` 이 아니면 nullptr
    };

    /**
     * @class Mesh
     * @brief 인덱스 삼각형 메시입니다 — 고유 정점(위치, 노멀, UV, 색)과 삼각형마다 정점 번호 셋(uint32)입니다. GPU 정점 버퍼는 렌더 프록시(`getRenderData`)가 든다.
     * @details 언리얼 · 유니티 · Godot 과 같이 모든 메시가 인덱스를 가진다(색인 없는 모드는 없다). 구간 · LOD 는 인덱스 범위이고, 스킨 · 모프 · VAT 는 고유 정점 번호다.
     */
    class SW_API Mesh final
    {
    public:
        /**
         * @brief 생성 키입니다. create() 만 만들 수 있습니다.
         * @details 생성자가 이 키를 요구하므로 `make_shared<Mesh>()` 도 스택의 `Mesh x;` 도 컴파일되지 않는다.
         *          모든 Mesh 가 Engine 안에서 shared_ptr 로 만들어진다는 것을 컴파일러가 보장한다. 그래서 렌더 패킷이
         *          소유권을 가질 수 있고, 제어 블록이 모듈 DLL 에 있는 일이 없다. 린트가 아니라 타입이 지킨다.
         */
        using CreateKey = OwnerKey<Mesh>;
        /** @brief create() · createForAsset() 전용 생성자입니다. 빈 메시와 그 렌더 프록시(GPU 버퍼 없음)를 만듭니다. */
        Mesh( const CreateKey&, MeshCPUAccess cpuAccess, AssetID sourceAsset ) noexcept;
        /** @brief 렌더 프록시를 함께 놓습니다 — 프록시 소멸자가 정점 버퍼를 디바이스에 돌려준다(`MeshRenderData`). */
        ~Mesh();

        /** @brief 복사를 금지합니다. */
        Mesh( const Mesh& ) = delete;
        /** @brief 대입을 금지합니다. */
        Mesh& operator=( const Mesh& ) = delete;

        /**
         * @brief 빈 메시를 Engine.dll 안에서 shared_ptr 로 만듭니다.
         * @details 도형을 만드는 것은 이 클래스의 일이 아니다. `PrimitiveMeshBuilder` 이 이 함수로 메시를 만들어 정점을 채운다.
         *          Mesh 가 책임지는 것은 정점 버퍼와 그 수명뿐이다.
         * @param cpuAccess CPU 정점을 업로드 뒤에도 쥐는가입니다. 되읽을 파일이 없는 메시라 `Keep` 만 된다(assert) — 놓을 수 있는 것은 `createForAsset` 의 파일 메시다
         */
        static shared_ptr<Mesh> create( MeshCPUAccess cpuAccess );
        /** @brief `.mesh` 파일 @p sourceAsset 에서 읽어 채울 빈 메시를 만듭니다. `ReleaseAfterUpload` 면 GPU 에 올린 뒤 CPU 정점을 놓고 필요할 때 이 파일을 다시 읽는다(메시 캐시가 부른다). */
        static shared_ptr<Mesh> createForAsset( const AssetID& sourceAsset, MeshCPUAccess cpuAccess );
        /**
         * @brief 읽은 `.mesh` 내용 @p data 로 채운 메시를 만듭니다(`createForAsset` + 정점 · 스킨 · 모프 · 구간 · LOD · 임포스터). 구간 · LOD 가 정점과 맞지 않으면 nullptr 입니다.
         * @details 메시 캐시의 로드가 쓰고, 캐시를 거치지 않고 디스크의 지금 바이트를 읽어야 하는 쪽(임포트 워커의 굽기 — 캐시의 살아 있는 메시는 방금 다시 임포트한 파일보다 낡을 수 있다)도 쓴다.
         */
        static shared_ptr<Mesh> createFromAssetData( const AssetID& sourceAsset, MeshAssetData&& data, MeshCPUAccess cpuAccess );
        /**
         * @brief 내용 전부(정점 · 스킨 · 모프 · 구간 · LOD · 임포스터)를 @p data 로 바꿉니다. 없는 칸은 지운다(옛 스킨 · 모프가 남지 않는다).
         * @details 하나라도 맞지 않으면 false 이고 메시는 반쯤 바뀐 상태다. 제자리에서 바꾸는 쪽(핫 리로드)은 먼저 사본을 `createFromAssetData` 로 검사한 뒤 부른다.
         */
        [[nodiscard]] bool replaceContent( MeshAssetData&& data );
        /**
         * @brief 스킨 없는 모프 메시(블렌드 셰이프만 있는 소품 · 얼굴)를 본 하나에 가중치 1 로 묶은 스킨 원본을 돌려줍니다(정점 · 구간 · LOD · 모프 타깃 복사).
         * @details 모프 가중치는 GPU 스키닝 컴퓨트가 스키닝 앞에 건다. 스킨이 없으면 그 길에 들지 못하므로 고정 본 하나를 준다(임포트가 몸에 합칠 때와 같은 규칙).
         *          `SkeletalMeshComponent` 가 이런 메시를 받으면 이 함수로 원본을 바꿔 그린다 — 스켈레톤이 없으면 암묵 스켈레톤(본 하나)이다.
         *          같은 원본(내용 번호)의 유닛은 한 벌을 나눈다 — 스킨 결과는 칸마다라 원본은 하나면 되고, 유닛마다 사본이면 정점 풀 · 배치가 유닛마다 갈린다(docs/agents/Rendering.md 메시).
         *          약한 참조라 그리는 유닛이 없으면 사라지고, 핫 리로드한 원본은 내용 번호가 바뀌어 새 것을 받는다. 어느 스레드에서 불러도 된다.
         */
        static shared_ptr<Mesh> getOrCreateRigidSkinSource( const Mesh& source );

        /**
         * @brief 고유 정점과 인덱스를 설정합니다. 탄젠트는 받은 값을 버리고 `computeTangents` 로 다시 구합니다.
         * @details 인덱스 수가 3 의 배수이고 번호가 정점 수보다 작아야 한다 — 아니면 오류를 남기고 메시를 비운 채 false 다.
         */
        [[nodiscard]] bool setGeometry( vector<MeshVertex>&& listVertex, vector<uint32>&& listIndex );
        /**
         * @brief 탄젠트가 이미 들어 있는 고유 정점과 인덱스를 그대로 설정합니다(`.mesh` 를 읽은 값, 다른 메시의 사본). 검사는 `setGeometry` 와 같습니다.
         * @details 정점 수가 바뀌면 스킨 · 모프 타깃을, 인덱스 수가 바뀌면 구간을 뗀다(옛 번호 · 범위가 새 기하 밖을 가리킨다). 실패로 비운 메시도 같다.
         */
        [[nodiscard]] bool setGeometryWithTangents( vector<MeshVertex>&& listVertex, vector<uint32>&& listIndex );
        /**
         * @brief 삼각형 목록 정점(정점 셋이 삼각형 하나, 공유 정점 없음)을 설정합니다 — 인덱스는 0..n-1 입니다. 탄젠트는 `computeTangents` 로 다시 구합니다.
         * @details 탄젠트는 위치 · 노멀 · UV 에서 나오는 값이라(경계 반지름처럼) 메시가 정한다. 정점을 만드는 쪽(도형 · 지형 · 물 · 잘린 조각 · 테스트)은
         *          탄젠트를 채우지 않아도 되고, 채우지 않은 정점이 0 탄젠트로 그려지는 일이 없다. 이미 구한 탄젠트(`.mesh`)는 `setGeometryWithTangents` 로 넣는다
         *          (임포트가 `computeTangents` 로 구해 파일에 실은 값이라 런타임이 로드마다 다시 구하지 않는다 — 언리얼 · 유니티가 임포트 때 MikkTSpace 를 베이크하는 것과 같다).
         */
        void setVertices( const vector<MeshVertex>& listVertex );
        void setVertices( vector<MeshVertex>&& listVertex );
        /** @brief 게임 코드의 정점(`MeshBuildVertex`)으로 `setVertices` 와 같이 설정합니다 — GPU 정점 칸으로 옮기는 일은 여기 하나다. */
        void setBuildVertices( const vector<MeshBuildVertex>& listVertex );
        /**
         * @brief 인덱스 삼각형의 탄젠트(`MeshVertex::_arrTangent`)를 위치 · 노멀 · UV 로 구합니다. 기준은 이 함수 하나입니다(런타임 · 임포트 · `.mesh` 쓰기).
         * @details MikkTSpace 와 같은 규약이다 — 면마다 UV 기울기에서 탄젠트 · 바이탄젠트를 구해 모서리 각도로 가중하고, 위치 · 노멀 · UV 가 비트까지 같은 정점끼리
         *          (손잡이가 같은 면끼리만) 모아 더한 뒤 노멀에 직교화한다. W 는 바이탄젠트 부호(cross( N, T ) 와 면의 바이탄젠트가 같은 쪽이면 +1)다.
         *          UV 가 퇴화해(면적 0) 기울기가 없는 정점은 노멀에 수직이고 +X 에 가장 가까운 방향을 받는다(노멀이 X 축이면 +Z). 셰이더의 노멀 맵은 평평한 맵에서 노멀을 그대로 낸다.
         */
        static void computeTangents( vector<MeshVertex>& inoutListVertex, const vector<uint32>& listIndex );
        /**
         * @brief `computeTangents` 가 표시한 이음매 정점에 변 묶음을 적어 이음매 변과 안쪽 변을 두 끝점만으로 가르게 합니다(`MeshVertex::isSeamEdge`).
         * @details 헐 셰이더는 이웃 삼각형을 모른다 — 변을 가르려면 두 끝점의 값뿐이다. 이음매 변마다 두 끝이 비트 하나를 나눠 갖고, 이음매가 아닌 변으로 이어진 정점과는 비트를 나누지 않는다
         *          (그래프 색칠, 비트 6 개). 끝점 하나만 갈린 이음매 변(다트의 끝)의 다른 끝도 이음매 정점이 된다. 정렬이 들어 임포트(`.mesh` 쓰기) · 내장 도형만 부른다 — 런타임에 짓는 메시는
         *          모든 비트(두 끝이 이음매면 이음매 변)로 둔다.
         */
        static void refineSeamEdges( vector<MeshVertex>& inoutListVertex, const vector<uint32>& listIndex );
        /** @brief `computeTangents` 뒤 `refineSeamEdges` 를 정점 정렬 한 번으로 합니다(`.mesh` 쓰기). */
        static void computeTangentsAndRefineSeamEdges( vector<MeshVertex>& inoutListVertex, const vector<uint32>& listIndex );
        /** @brief 삼각형 목록 정점(인덱스 0..n-1)의 탄젠트를 구합니다. */
        static void computeTangents( vector<MeshVertex>& inoutListVertex );
        /** @brief 삼각형 목록(정점 셋이 삼각형 하나)의 인덱스 0..@p vertexCount-1 입니다. */
        static vector<uint32> makeTriangleListIndices( uint32 vertexCount );
        /**
         * @brief 삼각형 목록에서 모든 칸(위치 · 노멀 · UV · 색 · 탄젠트)이 비트까지 같은 정점을 하나로 합쳐 고유 정점과 인덱스로 만듭니다. 마지막 덜 찬 삼각형은 버립니다.
         * @details 그림은 비트까지 같다 — 합치는 정점은 셰이더가 받는 값이 같다. 고유 정점은 처음 쓰인 순서다(정점 읽기가 삼각형 순서를 따른다).
         *          탄젠트를 먼저 구한 정점을 넘긴다(구하기 전에 합치면 이웃 면의 탄젠트가 합쳐진 정점 하나에 모여 값이 달라진다 — 결과는 같지만 순서를 고정한다).
         */
        static void weldTriangleList( const vector<MeshVertex>& listTriangleVertex, vector<MeshVertex>& outListVertex, vector<uint32>& outListIndex );
        /**
         * @brief 삼각형 목록 정점을 탄젠트를 구한 뒤 합쳐(`weldTriangleList`) 설정합니다. 정점마다의 스킨 · 모프를 뒤따라 붙이지 않는 생산자(도형 · 지형 · 물)가 씁니다.
         * @details 정점 번호가 바뀌므로, 삼각형 목록 순서로 스킨 · 모프를 만든 생산자는 `setVertices` 를 쓴다.
         */
        void setTriangleListWelded( vector<MeshVertex> listTriangleVertex );
        /**
         * @brief CPU 정점을 읽는 접근 토큰입니다(`MeshCPUView` — CPU 정점의 유일한 입구, R-15). `Keep` 이 아니면 오류를 남기고 빈 토큰을 돌려준다.
         */
        [[nodiscard]] MeshCPUView getCPUView() const;
        /** @brief CPU 정점을 업로드 뒤에도 쥐는가입니다. `Keep` 이면 `getCPUView` 로 읽을 수 있다. */
        MeshCPUAccess getCPUAccess() const { return _cpuAccess.load( std::memory_order_acquire ); }
        /** @brief 이 메시를 읽은 `.mesh` 의 에셋 id 입니다. 절차 메시는 비어 있다. */
        const AssetID& getSourceAsset() const { return _sourceAsset; }
        /** @brief `getSourceAsset` 의 해시(FNV1a64, 대소문자 무시)입니다. 절차 메시는 0 입니다. 실행과 무관해 불투명 배치 정렬이 메시 사이 차례를 이것으로 정한다. */
        uint64 getSourceAssetHash() const { return _sourceAssetHash; }
        /** @brief CPU 정점을 지금 쥐고 있으면 `Keep` 으로 바꾸고 true 입니다. 이미 놓았으면 바꾸지 않고 false 입니다(파일을 다시 읽는 것은 `retainCPUVertices`). 어느 스레드에서 불러도 된다. */
        [[nodiscard]] bool tryRetainCPUVertices();
        /**
         * @brief CPU 정점을 `Keep` 으로 바꿉니다. 이미 놓았으면 원본 파일(`getSourceAsset`)을 다시 읽어 되돌립니다(디스크 읽기, 메시 캐시의 로드 단계가 부른다).
         * @return 파일을 읽지 못하거나 파일의 정점 수가 올린 것과 다르면(디스크에서 바뀌었고 아직 다시 읽지 않았다) 오류를 남기고 false 입니다.
         */
        [[nodiscard]] bool retainCPUVertices();
        /** @brief 지금 쥔 CPU 정점(LOD 0 + 낮은 단계)의 바이트입니다(메모리 보고). 놓았으면 0 입니다. */
        uint64 getCPUVertexBytes() const;
        /** @brief 삼각형마다 정점 번호 셋입니다(LOD 0). */
        const vector<uint32>& getIndices() const { return _listIndex; }
        /** @brief LOD 0 의 인덱스 수입니다(삼각형 수 × 3). */
        uint32 getIndexCount() const { return static_cast<uint32>( _listIndex.size() ); }

        /**
         * @brief 이 메시의 정점을 GPU 가 변형해도 되는지 표시합니다(기본은 꺼짐).
         * @details 유니티의 `Mesh.vertexBufferTarget |= Raw` 옵트인에 해당한다. 켠 메시만 모프 풀에
         *          들어간다. 모두 넣으면 풀이 쓸데없이 커지고, 예산을 넘긴 메시는 어차피 레스트로 그려진다.
         * @note GPU 쪽 변형은 CPU 사본(`MeshCPUView::getVertices`)에 반영되지 않는다. 유니티 문서도 같은 주의를 준다.
         *       CPU 는 레스트 포즈만 안다(피킹과 바운드는 그 값을 본다).
         */
        void setGPUMorphEnabled( bool bEnabled );
        /** @brief GPU 모프를 요청했는지 반환합니다. */
        bool isGPUMorphEnabled() const { return _bGPUMorph != SW_FALSE; }

        /**
         * @brief 동적 메시(천 같은 시뮬레이션 결과)의 삼각형 목록 정점을 넣습니다(언리얼 `UpdateMeshSection` · 유니티 `Mesh.SetVertices` 자리). 게임 스레드만 부릅니다.
         * @details 첫 호출은 `setVertices` 로 기하를 만들고 메시를 동적으로 바꾼다. 그 뒤로는 내용 토큰 · 인덱스 · 버퍼를 그대로 두고 정점과 경계만 새 벌(`MeshDynamicVertices`)로
         *          바꿔 끼운다. 렌더 스레드는 Mesh 의 정점을 읽지 않고 스냅샷이 붙든 벌을 정점 풀의 같은 구간(풀 밖이면 자기 정점 버퍼)에 덮어 올린다.
         *          UV 밀도 · 평균 변 길이는 첫 기하의 값이다. 동적 메시는 업로드 큐(`GPUUploadQueue`)에 넣지 않는다.
         *          동적 메시는 `setGeometry` · `setSkin` · `setLODs` 를 거절한다(렌더 스레드가 첫 기하를 읽는다).
         *          탄젠트는 갱신마다 `computeTangents` 와 비트까지 같은 값이다. 어느 정점끼리 묶이는지(위상)가 앞 갱신과 같으면 그때 세운 정점 순서를 다시 써 정렬하지 않는다
         *          (언리얼 · 유니티의 동적 메시가 인덱스 버퍼를 한 번 받고 정점만 갈아 끼우는 자리 — 여기는 삼각형 목록이라 묶음이 그 위상이다).
         * @return 정점이 삼각형 목록이 아니거나, 이미 동적인 메시와 수가 다르거나, 처음 바꾸는 메시가 `Keep` 이 아니거나 스킨이 있으면 false 이고 메시는 그대로다.
         */
        [[nodiscard]] bool setDynamicVertices( vector<MeshVertex>&& listVertex );
        /** @brief 동적 메시(`setDynamicVertices`)면 true 입니다. */
        bool isDynamic() const { return _bDynamic != SW_FALSE; }
        /** @brief 지금 벌입니다(동적 메시가 아니면 nullptr). 게임 스레드만 부릅니다. */
        const shared_ptr<const MeshDynamicVertices>& getDynamicVertices() const { return _pDynamicVertices; }

        /**
         * @brief GPU 정점 형식(속성 스트림)을 정합니다. 기본은 `Packed`(노멀 · 탄젠트 snorm8). GPU 에 올리기 전에 정한다.
         * @details 노멀 · 탄젠트 칸에 단위 벡터가 아닌 데이터를 싣는 메시(지형 형태 변환 — `TerrainMeshBuilder`)는 `Full` 이어야 한다. 바꾸면 내용 번호를 새로 받아
         *          정점 풀이 다시 올린다. 배치의 머티리얼 PSO 가 이 형식으로 지어진다(언리얼에서 메시 종류가 vertex factory 를 고르는 자리).
         */
        void setVertexFormat( MeshVertexFormat format );
        /** @brief GPU 정점 형식을 반환합니다. */
        MeshVertexFormat getVertexFormat() const { return _vertexFormat; }
        /** @brief GPU 정점 버퍼에서 속성 구간이 시작하는 바이트입니다(위치 구간 뒤 — `RHIMeshVertexStreams`). 슬롯 2 를 여기서 건다. */
        uint32 getAttributeStreamOffset() const;

        /**
         * @brief 모프 컴퓨트가 기본 물결 대신 실행할 변형 프로그램(float4 목록)을 넣습니다. 빈 목록이면 프로그램을 뗍니다. 내용 번호는 바뀌지 않습니다.
         * @details 메시 모디파이어 미리보기(`Game_EditorPlugin_MeshModifiers`)가 쓴다 — 모양은 `mesh_modifier.hlsli` 머리 주석이 기준이다. GPU 모프(`setGPUMorphEnabled`)가 켜진 메시에만 걸린다.
         *          게임 스레드가 아무 때나 바꾸고 렌더 스레드는 프레임마다 사본을 잡아 읽으므로(잠금) 정점 버퍼를 다시 만들지 않고 매개변수만 바꿀 수 있다.
         *          목록은 엔진 안에서 복사해 든다 — 넘긴 쪽(확장 모듈)이 내려가도 소멸 코드가 엔진에 남는다.
         */
        void setGPUDeformProgram( const vector<float4>& listProgram );
        /** @brief 변형 프로그램의 사본(공유)입니다. 없으면 nullptr 입니다. 렌더 스레드가 프레임마다 부릅니다. */
        shared_ptr<const vector<float4>> getGPUDeformProgram() const;
        /** @brief 변형 프로그램을 바꿀 때마다 오르는 번호입니다(0 은 한 번도 넣지 않음). 모프 풀이 다시 올릴지 이 값으로 정합니다. */
        uint64 getGPUDeformProgramGeneration() const { return _deformProgramGeneration.load( std::memory_order_acquire ); }

        /**
         * @brief 스킨(정점마다의 본 영향과 역 바인드)을 설정합니다. 내용 번호가 바뀝니다. 빈 목록은 스킨을 지우고 true 입니다.
         *        길이가 정점 수와 다르거나 역 바인드가 없거나 뼈 번호가 본 수 밖이거나 CPU 정점을 이미 놓았으면 오류를 남기고 스킨을 지운 채 false 입니다.
         * @details 스킨이 있는 메시는 GPU 스키닝 풀(모프 풀의 스킨 구간)에 들어가 정점 셰이더가 변형된 정점을 읽는다. 팔레트(본 행렬)는
         *          메시가 아니라 그것을 그리는 컴포넌트가 프레임마다 낸다(`SkeletalMeshComponent`). 그래서 포즈가 다른 캐릭터는 메시 객체를 따로 둔다.
         * @param skinBinding 본마다 역 바인드(길이가 팔레트 길이)와 본 배치 지문입니다.
         */
        [[nodiscard]] bool setSkin( vector<MeshSkinVertex> listSkinVertex, MeshSkinBinding skinBinding );
        /** @brief 정점마다의 본 영향입니다. 스킨이 없으면 비어 있습니다. */
        const vector<MeshSkinVertex>& getSkinVertices() const { return _listSkinVertex; }
        /** @brief 스킨이 있으면 true 입니다. */
        bool hasSkin() const { return _skinBinding.hasSkinFor( _listSkinVertex.size(), _vertexCount ); }
        /** @brief 메시가 쓰는 본 수(팔레트 길이)입니다. 스킨이 없으면 0 입니다. */
        uint32 getSkinBoneCount() const { return _skinBinding.getBoneCount(); }
        /** @brief 역 바인드와 본 배치 지문입니다. 스킨이 없으면 비어 있습니다. */
        const MeshSkinBinding& getSkinBinding() const { return _skinBinding; }
        /**
         * @brief 모프 타깃(블렌드 셰이프)을 설정합니다. 내용 번호가 바뀝니다. 정점 번호가 범위 밖인 차이가 있거나 CPU 정점을 이미 놓았으면 오류를 남기고 타깃을 비운 채 false 입니다.
         * @details 타깃은 GPU 스키닝 컴퓨트가 스키닝 앞에 가중치만큼 더한다(모프 풀의 원본 데이터이며 사본은 공유한다). 가중치는 메시가 아니라 그리는 유닛이 낸다
         *          (`SkeletalMeshComponent::setMorphWeight`). 그래서 모프 타깃이 있는 메시는 스킨 구간으로 간다(스킨이 없으면 임포트가 고정 본 하나를 준다).
         */
        [[nodiscard]] bool setMorphTargets( vector<MeshMorphTarget> listTarget );
        /**
         * @brief 구간을 설정합니다. 구간은 인덱스 범위 안이고 3 의 배수이며 이름이 겹치지 않아야 합니다 — 아니면 오류를 남기고 구간을 비운 채 false 입니다.
         *        인덱스가 0 인 구간은 이름은 있되 그릴 것이 없는 구간입니다(외형 조립이 덮인 삼각형을 모두 뺀 구간 — 그 구간 컴포넌트는 아무것도 그리지 않는다).
         * @details 내용 번호는 바꾸지 않는다(정점이 그대로라 정점 · 모프 풀을 다시 올릴 이유가 없다). 그리는 범위는 배치 키라 다음 수집이 다시 나눈다.
         *          LOD 가 있으면 빈 목록만 받고, 그때 단계의 구간 범위(`MeshLOD::_listSectionRange`)도 함께 비운다 — 구간 수와 범위 수가 늘 같다.
         */
        [[nodiscard]] bool setSections( vector<MeshSection> listSection );
        /** @brief 구간들입니다. 비면 구간이 없는 메시(전체가 하나)입니다. */
        const vector<MeshSection>& getSections() const { return _listSection; }
        /**
         * @brief 낮은 상세 단계(LOD 1 이상)를 설정합니다. 정점은 탄젠트가 든 값이어야 합니다(`.mesh` 를 읽은 값 — 쓰기가 단계마다 `computeTangents` 로 구했다).
         * @details 단계마다 정점이 있고 인덱스 수가 0 이 아닌 3 의 배수이며 번호가 그 단계 정점 안이고, 오차는 0 이상 유한하며 단계가 낮아질수록 작아지지 않아야 한다. 정점 애니메이션이 있는 메시는
         *          LOD 를 받지 않는다. 구간 있는 메시는 단계마다 구간 범위(`MeshLODLevel::_listSectionRange`, 구간 순서 · 수가 LOD 0 과 같다)를 받는다 — 구간을 먼저 설정한다.
         *          모프 타깃이 있는 메시도 받지만 낮은 단계 정점은 모프 차이가 없다(먼 캐릭터의 표정은 보이지 않는다. 언리얼도 낮은 LOD 의 모프 타깃을 덜어 낸다). 스킨드 메시는 받는다. 단계마다 스킨 정점(`MeshLODLevel::_listSkinVertex`)이 정점과 같은 길이로 오고 뼈 번호가 `getSkinBoneCount` 안이어야 하며,
         *          스킨 없는 메시의 단계는 스킨이 없어야 한다(그래서 스킨을 먼저 설정한다 — `setSkin` 은 LOD 를 뗀다). GPU 스키닝은 LOD 0 뒤의 낮은 단계 정점도 변형한다.
         *          어기면 오류를 남기고 LOD 를 비운 채 false 입니다. 빈 목록은 LOD 를 뗀다.
         *          CPU 정점(`MeshCPUView::getVertices`)은 LOD 0 그대로다 — 물리 · 내비 · 피킹은 LOD 를 보지 않는다. 내용 번호가 바뀐다(정점 풀이 다시 올린다).
         */
        [[nodiscard]] bool setLODs( vector<MeshLODLevel> listLevel );
        /** @brief LOD 1 이상의 범위입니다(그릴 흐름 기준). 비면 LOD 0 하나입니다. */
        const vector<MeshLOD>& getLODs() const { return _listLOD; }
        /** @brief LOD 단계 수입니다(LOD 0 포함, 1 이상). */
        uint32 getLODCount() const { return 1u + static_cast<uint32>( _listLOD.size() ); }
        /** @brief LOD 1 이상의 인덱스를 단계 순서로 이은 것입니다. 값은 정점 흐름(LOD 0 뒤에 낮은 단계 정점) 번호입니다. */
        const vector<uint32>& getLODIndices() const { return _listLODIndex; }
        /** @brief LOD 1 이상 정점의 본 영향을 `getLODVertices` 와 같은 순서로 이은 것입니다. 스킨드 메시만 가지며 아니면 비어 있습니다. GPU 스키닝이 LOD 0 의 스킨 뒤에 붙입니다. */
        const vector<MeshSkinVertex>& getLODSkinVertices() const { return _listLODSkinVertex; }
        /** @brief 그릴 정점 흐름의 길이입니다(LOD 0 + 낮은 단계). 정점 풀 · 정점 버퍼가 이만큼 올린다. */
        uint32 getDrawVertexCount() const { return _vertexCount + _lodVertexCount; }
        /** @brief 그릴 인덱스 흐름의 길이입니다(LOD 0 + 낮은 단계). */
        uint32 getDrawIndexCount() const { return static_cast<uint32>( _listIndex.size() + _listLODIndex.size() ); }
        /**
         * @brief LOD 사슬의 마지막 단계인 팔면체 임포스터를 겁니다(`.mesh` 의 `IMPO` 덩어리, 메시 캐시가 건다). 프레임 수 0 은 떼기이고, 칸이 틀렸으면(`MeshImpostor::isValid`) 오류를 남기고 뗀다.
         * @details 그리는 쪽은 식생이다(`FoliageComponent` 가 먼 셀을 임포스터 쿼드로 바꿔 그린다 — 언리얼 HLOD · SpeedTree 빌보드 단계 자리). 정점 · 내용 번호는 그대로다.
         */
        void setImpostor( const MeshImpostor& impostor );
        /** @brief 임포스터 서술입니다. `hasImpostor` 가 거짓이면 빈 값입니다. */
        const MeshImpostor& getImpostor() const { return _impostor; }
        /** @brief 임포스터가 있으면 true 입니다. */
        bool hasImpostor() const { return _impostor._framesPerAxis != 0u; }
        /** @brief 이름의 구간 번호입니다. 없으면 비어 있습니다. */
        [[nodiscard]] optional<uint32> findSectionIndex( const hashed_string& name ) const;
        /** @brief 모프 타깃들입니다. */
        const vector<MeshMorphTarget>& getMorphTargets() const { return _listMorphTarget; }
        /** @brief 모프 타깃 수입니다. */
        uint32 getMorphTargetCount() const { return static_cast<uint32>( _listMorphTarget.size() ); }
        /** @brief 이름으로 모프 타깃 번호를 찾습니다. 없으면 없음입니다. */
        optional<uint32> findMorphTargetIndex( const hashed_string& name ) const;

        /**
         * @brief 정점 애니메이션 테이블(VAT)을 설정합니다. 설정한 메시는 스키닝 대신 정점 셰이더가 테이블을 인스턴스마다의 시각으로 읽습니다(먼 군중). 내용 번호가 바뀝니다.
         * @details 테이블은 같은 원본과 같은 클립을 쓰는 모든 캐릭터가 공유한다(메시 객체 하나이므로 배치 하나, 드로우 하나다). 스킨은 설정하지 않는다.
         */
        void setVertexAnimation( shared_ptr<const MeshVertexAnimation> animation );
        /** @brief 정점 애니메이션 테이블입니다. 없으면 nullptr 입니다. */
        const MeshVertexAnimation* findVertexAnimation() const { return _vertexAnimation.get(); }
        /** @brief 정점 개수(LOD 0)를 반환합니다. CPU 정점을 놓았어도 그대로다. */
        uint32 getVertexCount() const { return _vertexCount; }
        /**
         * @brief 경계 상자 중심(`getLocalBoundsCenter`)에서 가장 먼 정점까지의 거리입니다(상자 중심 경계 구의 반지름). `setVertices` 가 구합니다.
         * @details 언리얼 `FBoxSphereBounds` 처럼 구의 중심은 원점이 아니라 상자 중심이다 — 발밑 피벗 캐릭터를 원점 중심 구로 감싸면 반지름이 키만큼이라
         *          LOD 화면 크기가 두 배, 컬링 구가 몇 배로 부푼다. 컴포넌트의 경계(`MeshComponent::tryGetWorldBounds`)와 GPU 컬링이 이 구를 쓴다.
         */
        float32 getBoundingRadius() const { return _boundingRadius; }
        /**
         * @brief UV 밀도 — UV 한 단위가 덮는 메시 공간 길이(면적 가중 평균의 제곱근 `sqrt( Σ 면적 / Σ UV 면적 )`)입니다. `setVertices` 가 경계와 함께 구합니다. UV 가 없으면 0 입니다.
         * @details 텍스처 밉 스트리밍의 우선도가 쓴다 — 화면에서 같은 크기라도 UV 를 촘촘히 펼친(타일링한) 메시는 텍스처의 위쪽 밉이 더 필요하다(언리얼 텍스처 스트리밍 빌드의 UV density 와 같은 값).
         *          경계 반지름처럼 정점에서 바로 구한다 — 파일 · 내장 도형 · 절차 메시 · 조각 모두 같은 한 함수(`computeUVDensity`)를 거친다.
         */
        float32 getUVDensity() const { return _uvDensity; }
        /** @brief 삼각형 @p listIndex 의 메시 공간 면적 합과 UV 면적 합으로 UV 밀도를 구합니다(`getUVDensity`). UV 면적이 0 이면 0 입니다. */
        [[nodiscard]] static float32 computeUVDensity( const vector<MeshVertex>& listVertex, const vector<uint32>& listIndex );
        /**
         * @brief 평균 변 길이(메시 공간) — 평균 넓이 정삼각형의 변입니다. `setVertices` 가 UV 밀도와 함께 구합니다. 삼각형이 없으면 0 입니다.
         * @details 머티리얼 변위가 원래 꼭짓점의 높이 밉을 고를 때 쓴다 — 꼭짓점을 나누는 패치마다 변이 달라, 메시 하나에 같은 값이어야 틈이 없다(material_displacement.hlsli `Displacement::computeVertexHeightMipLevel`).
         */
        float32 getMeanEdgeLength() const { return _meanEdgeLength; }
        /** @brief 삼각형 @p listIndex 의 메시 공간 면적 합과 수로 평균 변 길이를 구합니다(`getMeanEdgeLength`). */
        [[nodiscard]] static float32 computeMeanEdgeLength( const vector<MeshVertex>& listVertex, const vector<uint32>& listIndex );
        /** @brief 정점의 축 정렬 경계 상자입니다(`getLocalBoundsMin` · `getLocalBoundsMax`). 정점이 없으면 원점 한 점입니다. 임포스터 굽기도 같은 정의를 쓴다. */
        [[nodiscard]] static AABB computeLocalBounds( const vector<MeshVertex>& listVertex );
        /** @brief @p center 에서 가장 먼 정점까지의 거리입니다. 상자 중심을 넘기면 `getBoundingRadius` 와 같은 구입니다(언리얼 `FBoxSphereBounds` 의 구). */
        [[nodiscard]] static float32 computeBoundingRadius( const vector<MeshVertex>& listVertex, const float3& center );
        /** @brief 메시 공간 경계 상자의 중심입니다(경계 구의 중심). 정점이 없으면 원점입니다. */
        const float3& getLocalBoundsCenter() const { return _localBoundsCenter; }
        /** @brief 메시 공간의 축 정렬 경계(최소)입니다. 정점이 없으면 원점입니다. `setVertices` 가 구합니다. */
        const float3& getLocalBoundsMin() const { return _localBoundsMin; }
        /** @brief 메시 공간의 축 정렬 경계(최대)입니다. */
        const float3& getLocalBoundsMax() const { return _localBoundsMax; }
        /**
         * @brief 이 메시 내용의 정체성 토큰입니다(`IdentityToken`). 만들 때와 `setVertices` 때마다 새 토큰을 받습니다.
         * @details 정점 풀과 모프 풀은 메시 집합이 그대로인지를 이 토큰으로 판단한다. 포인터만 보면 메시가 지워진 위치에 새 메시가
         *          생기거나(할당기는 같은 크기의 공간을 곧바로 다시 준다) 같은 메시의 정점을 바꿀 때 "같은 집합" 으로 보여 옛 정점을 그린다.
         *          기억하는 쪽은 토큰을 값으로 들어 주소 재사용이 없다 — 프로세스 번호 발급기를 두지 않는다(언리얼 `FRenderResource` 가 GPU 자원을 객체 수명에 묶는 자리).
         *          스킨 데이터(레스트 정점과 가중치)의 식별자도 이 토큰이다. 모프 풀이 같은 토큰의 스킨 칸들을 한 원본 구간으로 묶는다(언리얼 스킨 캐시가
         *          같은 스켈레탈 메시의 정점 팩토리를 공유하는 방식). 캐릭터마다 사본을 두지 않고 결과만 스킨 칸(`AnimationSkinAllocation`)마다다.
         */
        const IdentityToken& getContentID() const { return _contentID; }
        /** @brief @p listMesh 의 내용 토큰이 차례대로 @p listContentID 와 같으면 true 입니다. null 메시는 다르다고 본다. 풀이 메시 목록이 지난번과 같은지 이것으로 본다. */
        static bool isSameContentList( const vector<Mesh*>& listMesh, const vector<IdentityToken>& listContentID );
        /** @brief @p listMesh 의 내용 토큰을 차례대로 @p outListContentID 에 담습니다(앞 내용은 지운다, null 메시는 빈 토큰). */
        static void collectContentIDs( const vector<Mesh*>& listMesh, vector<IdentityToken>& outListContentID );

        /**
         * @brief GPU 정점 · 인덱스 버퍼(렌더 프록시)입니다. 렌더러 · 업로드 큐가 `MeshRenderData.h` 를 include 해 업로드 · 바인딩한다.
         * @details const 메시에서도 얻는다 — GPU 사본은 CPU 내용의 캐시라 그리는 쪽(const 소유)이 올린다. 수명은 메시와 같다.
         */
        MeshRenderData& getRenderData() const { return *_renderData; }

    private:
        /** @brief 강체 스킨 원본 한 벌을 새로 짓습니다(`getOrCreateRigidSkinSource` 의 캐시가 없을 때 부른다). */
        static shared_ptr<Mesh> createRigidSkinSource( const Mesh& source );
        /** @brief 정점에서 경계 반지름을 다시 구합니다. */
        void refreshBoundingRadius();
        /** @brief 낮은 단계를 뗍니다(정점 · 스킨이 바뀌어 옛 단계가 맞지 않을 때). */
        void clearLODs();
        /** @brief 동적 메시면 @p pWhat 을 걸 수 없다고 남기고 true 입니다. */
        [[nodiscard]] bool rejectDynamicChange( const utf8* pWhat ) const;
        /** @brief 동적 메시의 갱신 정점에 탄젠트를 구합니다(`setDynamicVertices` 의 둘째 호출부터). 값은 `computeTangents` 와 비트까지 같고, 묶음이 앞 갱신과 같으면 정렬하지 않습니다. */
        void computeDynamicTangents( vector<MeshVertex>& inoutListVertex );
        /** @brief 스킨 · 모프처럼 CPU 정점이 있어야 하는 값을 걸 때 `Keep` 으로 바꿉니다. 이미 놓았으면 오류를 남기고 false 입니다(그 값은 걸지 않는다). */
        [[nodiscard]] bool tryRetainCPUVerticesFor( const utf8* pWhy );
        /** @brief (업로드 직전) CPU 정점이 있게 합니다 — 놓았으면(장치 교체) 원본 파일을 다시 읽습니다. 읽지 못하면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool ensureCPUVertices();
        /** @brief (업로드 뒤) `ReleaseAfterUpload` 면 CPU 정점을 놓습니다. */
        void releaseCPUVertices();
        /** @brief 원본 파일에서 CPU 정점을 다시 채웁니다(잠금 `_cpuVertexMutex` 안에서 부른다). */
        [[nodiscard]] bool reloadCPUVertices();

    private:
        friend class MeshCPUView;    // CPU 정점은 토큰으로만 읽는다
        friend class MeshRenderData; // GPU 에 올리는 쪽 — 올릴 때 읽고 올린 뒤 놓는다
        vector<MeshVertex>    _listVertex;
        uint32                _vertexCount{ 0 };             ///< LOD 0 정점 수 — CPU 정점을 놓아도 남는다
        uint32                _lodVertexCount{ 0 };          ///< 낮은 단계 정점 수의 합 — CPU 정점을 놓아도 남는다
        AssetID               _sourceAsset;                  ///< 되읽을 `.mesh`(절차 메시는 비어 있다)
        uint64                _sourceAssetHash{ 0 };         ///< `getSourceAssetHash`
        mutable mutex         _cpuVertexMutex;               ///< 놓기 · 되돌리기 · `Keep` 으로 바꾸기를 한 번에 하나만 한다
        atomic<MeshCPUAccess> _cpuAccess;                    ///< `Keep` 이 되면 다시 바뀌지 않는다(읽는 쪽이 잠그지 않는 까닭)
        atomic<uint8>         _bHoldsCPUVertices{ SW_TRUE }; ///< CPU 정점을 지금 쥐고 있는가(`_cpuVertexMutex` 안에서 바꾼다)
        /// @brief getIndices 를 참고하세요. 수는 3 의 배수이고 번호는 `_listVertex` 안입니다.
        vector<uint32> _listIndex;
        /// @brief setSkin 을 참고하세요. 비어 있거나 `_listVertex` 와 길이가 같습니다.
        vector<MeshSkinVertex> _listSkinVertex;
        /// @brief setSkin 을 참고하세요. 비어 있으면 스킨이 없습니다.
        MeshSkinBinding _skinBinding;
        /// @brief setMorphTargets 를 참고하세요.
        vector<MeshMorphTarget> _listMorphTarget;
        /// @brief setSections 를 참고하세요.
        vector<MeshSection> _listSection;
        /// @brief setLODs 를 참고하세요. LOD 1 이상의 범위(그릴 정점 흐름 기준)와 그 정점입니다.
        vector<MeshLOD>        _listLOD;
        vector<MeshVertex>     _listLODVertex;
        vector<uint32>         _listLODIndex;
        vector<MeshSkinVertex> _listLODSkinVertex;
        /// @brief setImpostor 를 참고하세요.
        MeshImpostor _impostor;
        /// @brief setVertexAnimation 을 참고하세요.
        shared_ptr<const MeshVertexAnimation> _vertexAnimation;
        /// @brief getBoundingRadius 를 참고하세요. setVertices 가 구합니다.
        float32 _boundingRadius{ 0.0f };
        /// @brief getUVDensity 를 참고하세요. setVertices 가 경계와 함께 구합니다.
        float32 _uvDensity{ 0.0f };
        /// @brief getMeanEdgeLength 를 참고하세요. setVertices 가 함께 구합니다.
        float32 _meanEdgeLength{ 0.0f };
        float3  _localBoundsCenter{};
        float3  _localBoundsMin{};
        float3  _localBoundsMax{};
        /// @brief getContentID 를 참고하세요. 만들 때와 setVertices 때 새로 받습니다.
        IdentityToken _contentID{ IdentityToken::make() };
        /// @brief setGPUMorphEnabled 를 참고하세요. 이 메시가 모프 풀에 들어갈지 여부입니다.
        uint8 _bGPUMorph{ SW_FALSE };
        /// @brief setDynamicVertices 를 참고하세요. 첫 호출에서 한 번 켜지고 바뀌지 않습니다(렌더 스레드가 읽는다).
        uint8 _bDynamic{ SW_FALSE };
        /// @brief 동적 메시의 지금 벌입니다. 게임 스레드만 읽고 바꿉니다.
        shared_ptr<const MeshDynamicVertices> _pDynamicVertices;
        /// @brief 동적 메시의 갱신이 마지막으로 정렬해 세운 정점 순서입니다(`computeDynamicTangents`). 묶음이 그대로인 갱신이 다시 씁니다. 게임 스레드만 읽고 바꿉니다.
        vector<uint32> _listDynamicWeldOrder;
        /// @brief setVertexFormat 을 참고하세요.
        MeshVertexFormat _vertexFormat{ MeshVertexFormat::Packed };
        /// @brief setGPUDeformProgram 을 참고하세요. 잠금(`_deformProgramMutex`) 안에서만 읽고 씁니다.
        shared_ptr<const vector<float4>> _deformProgram SW_GUARDED_BY( _deformProgramMutex );
        mutable mutex                                   _deformProgramMutex;
        atomic<uint64>                                  _deformProgramGeneration{ 0 };
        /// @brief getRenderData 를 참고하세요. 생성자가 만들고 소멸까지 바뀌지 않는다(널 아님).
        unique_ptr<MeshRenderData> _renderData;
    };
} // namespace sw
