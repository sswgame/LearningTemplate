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
#include "Core/Concurrency/Queue/SharedVectorPool.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Identity/IdentityToken.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Rendering/Graphics/Mesh/MeshImpostor.h"
#include "Engine/Rendering/Graphics/Mesh/MeshVertex.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct MeshAssetData;
    struct MeshVertexAnimation;
    class MeshRenderData;

    /**
     * @struct MeshSkinBinding
     * @brief 메시가 스켈레톤에 묶인 방식입니다 — 본마다 역 바인드(스킨 팔레트 = 역 바인드 * 모델 공간)와, 메시가 저작된 본 배치의 지문입니다.
     * @details 역 바인드는 메시의 값이다(언리얼 Skeletal Mesh 의 Ref Skeleton · 유니티 `Mesh.bindposes`). 그래서 스켈레톤 한 벌을 비율이 다른 메시가 나눠 쓰고,
     *          메시 한 벌을 비율이 다른 스켈레톤 변형에 그릴 수 있다. 본 수는 이 목록의 길이이고, 스켈레톤보다 짧으면 앞쪽 본만 쓴다(변형이 뒤에 붙인 본).
     */
    REFLECT( DevReflect )
    struct SW_API MeshSkinBinding
    {
        REFLECT_BODY( DevReflect );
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
         * @details 행렬이 스킨 팔레트(`SkeletalMeshComponent::computeSkinPalette`)면 CPU 스키닝(GPU 스키닝 컴퓨트와 같은 행렬 — 듀얼 쿼터니언 방식이면 근사)이고,
         *          `makeRebindMatrices` 면 다른 바인드 자세로 옮기기다. CPU 스키닝 한 벌 — 절단 조각 · 병합 · 편집기 표면 집기가 같이 쓴다.
         */
        static void skinVertex( const vector<float4x4>& listMatrix, const MeshSkinVertex& skin, MeshVertex& inoutVertex );

    private:
        /** @brief 본 하나의 역 바인드가 허용 오차 안이면 true 입니다. 본 수가 같아야 합니다. */
        bool hasSameBone( const MeshSkinBinding& other, size_t boneIndex ) const;
        /** @brief 한 팔레트로 함께 그릴 수 있으면 true 입니다 — 본 수와 역 바인드가 허용 오차 안이고 본 배치가 같습니다(`kAnyLayout` 은 어느 배치와도 맞습니다). */
        FUNCTION( TestCallable )
        bool matches( const MeshSkinBinding& other ) const;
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

    /**
     * @struct MeshLOD
     * @brief 그릴 흐름 안에서 LOD 단계 하나의 범위입니다. 정점 흐름은 LOD 0(`Mesh::CPUView::getVertices`) 뒤에 낮은 단계 정점(`Mesh::CPUView::getLODVertices`)이,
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
        /**
         * @struct Delta
         * @brief 모프 타깃 하나가 정점 하나를 옮기는 양(위치와 노멀 차이)입니다. 가중치가 1이면 레스트에 차이를 더한 값이 됩니다.
         */
        struct Delta
        {
            uint32 _vertexIndex{ 0 };
            float3 _position{};
            float3 _normal{};
        };

        hashed_string _name;
        vector<Delta> _listDelta;
    };

    /**
     * @struct MeshWeldTable
     * @brief 메시 정점(LOD 0)을 위치로 이은 형상(`CharacterMeshUtil::makeWeldedGeometry`)의 번호 표입니다. 피팅이 이음매 양쪽을 같이 움직이는 재료입니다.
     * @details 원본 메시 내용만으로 정해지고 정점마다 이웃 칸을 해시로 찾아 비싸다. 그래서 스킨드 `.mesh` 를 쓸 때 구워 싣고(`MeshAssetFormat`) 실행 중에는 읽기만 한다(언리얼이 스켈레탈 메시의
     *          겹친 정점 표 `FDuplicatedVerticesBuffer` 를 메시 빌드에서 만드는 자리). 차림마다의 결과는 굽지 않는다 — 원본마다 하나라 부품이 늘어도 조합만큼 늘지 않는다.
     *          원본 하나에서 뜬 실행 중 사본(`CharacterMeshUtil::createBakedMesh`)은 원본의 표를 옮겨 받는다(`Mesh::inheritWeldTable`). 위치를 옮겨도 이어짐은 원본의 것이다. 부품을 합친 메시는 부품 경계를 넘어 이어야 해 표가 없다.
     */
    struct SW_API MeshWeldTable
    {
        vector<uint32>         _listVertexToWelded{};  ///< 메시 정점 → 형상 정점 번호. 위치가 같은 정점은 한 번호이고, 번호는 정점 순서로 처음 나온 위치마다 는다
        vector<vector<uint32>> _listMorphFirstDelta{}; ///< 모프 타깃마다(메시의 타깃 순서) 형상 정점에 처음 닿는 차이의 번호(`MeshMorphTarget::_listDelta` 자리, 오름차순)

        /** @brief 표가 없으면 true 입니다(절차 메시 · 합친 메시 · 스킨 없는 `.mesh`). */
        bool isEmpty() const { return _listVertexToWelded.empty(); }
        /** @brief 정점과 모프 타깃에서 표를 만듭니다(`PositionWelder` 의 기본 허용 오차 10 마이크로미터). */
        [[nodiscard]] static MeshWeldTable make( const vector<MeshVertex>& listVertex, const vector<MeshMorphTarget>& listMorphTarget );
        /** @brief `_listVertexToWelded`(형상 정점 @p weldedCount 개)에서 `_listMorphFirstDelta` 를 다시 채웁니다. */
        void collectMorphFirstDeltas( uint32 weldedCount, const vector<MeshMorphTarget>& listMorphTarget );
    };

    /**
     * @struct MeshBounds
     * @brief 정점의 메시 공간 경계입니다 — 축 정렬 상자와, 그 상자 중심에서 가장 먼 정점까지의 구(언리얼 `FBoxSphereBounds` 자리). 메시 · 동적 메시의 벌 · 임포스터 굽기가 같은 정의를 쓴다.
     */
    struct SW_API MeshBounds
    {
        float3  _center{}; ///< 상자 중심이자 구의 중심
        float3  _min{};
        float3  _max{};
        float32 _radius{ 0.0f };

        /** @brief 정점의 경계입니다. 정점이 없으면 원점 한 점입니다. */
        [[nodiscard]] static MeshBounds compute( const vector<MeshVertex>& listVertex );
        /** @brief 위치 @p listPosition 을 @p positionToMesh 로 옮긴 자리의 경계입니다. 옮긴 정점으로 구한 경계와 비트까지 같다. */
        [[nodiscard]] static MeshBounds compute( const vector<float3>& listPosition, const float4x4& positionToMesh );
    };

    /**
     * @struct MeshDynamicVertices
     * @brief 동적 메시의 한 번 갱신분입니다(정점과 경계). 누가 쥔 벌은 바꾸지 않습니다 — 게임 스레드가 다른 벌을 채워 바꿔 끼우고, 렌더 스냅샷이 그때의 벌을 붙들어 그립니다.
     * @details 내용은 둘 중 하나다. 정점 전체(`_listVertex`, `Mesh::setDynamicVertices`)이거나 원천 위치(`_listSourcePosition`, `Mesh::setDynamicPositions` — 정점으로 펴는 일은 모프 컴퓨트가 한다).
     */
    struct MeshDynamicVertices
    {
        vector<MeshVertex> _listVertex{};
        MeshBounds         _bounds{};
        vector<float3>     _listSourcePosition{}; ///< 원천 공간의 위치. 정점 i 의 자리는 원천 `i % 원천 수` 를 `_sourceToMesh` 로 옮긴 것이다
        float4x4           _sourceToMesh{};       ///< 원천 공간 → 메시 공간

        /** @brief 되쓰는 벌(`SharedReusePool`)의 두 내용을 비웁니다. 용량은 남고, 경계 · 변환은 채우는 쪽이 덮어씁니다. */
        void clear()
        {
            _listVertex.clear();
            _listSourcePosition.clear();
        }

        /** @brief 원천 위치만 든 벌이면 true 입니다(`_listVertex` 가 비어 있다). */
        bool hasSourcePositions() const { return _listSourcePosition.empty() == false; }
        /** @brief 정점 @p vertexIndex 의 메시 공간 위치입니다. 정점 번호는 메시의 정점 수 안이어야 한다. */
        float3 getVertexPosition( size_t vertexIndex ) const
        {
            return hasSourcePositions() ? float3::transform( _listSourcePosition[vertexIndex % _listSourcePosition.size()], _sourceToMesh ) : _listVertex[vertexIndex].getPosition();
        }
    };

    /**
     * @enum MeshCPUAccess
     * @brief 메시의 CPU 정점을 GPU 업로드 뒤에도 쥐는가입니다(언리얼 `bAllowCPUAccess` · 유니티 Read/Write 자리). 만들거나 요청하는 쪽이 정합니다(`Mesh::create` · `MeshCache::request` — 기본값이 없다). CPU 정점을 읽는 길은 `Mesh::CPUView` 하나이고 `Keep` 메시에서만 얻는다.
     * @details 같은 파일의 요청이 갈리면 `Keep` 이 이긴다. 이미 놓은 메시에 `Keep` 요청이 오면 파일을 다시 읽어 되돌린다(`Mesh::retainCPUVertices`). 한 번 `Keep` 이 된 메시는 끝까지 쥔다.
     */
    ENUM()
    enum class MeshCPUAccess : uint8
    {
        Keep,               ///< CPU 정점을 쥔다 — 절차 메시(되읽을 파일이 없다) · 조립 · 베이크 · 내비 · 에디터 픽킹의 원본. 스킨 · 모프가 있는 메시는 저절로 이것이다(휴지 자세를 CPU 정점에서 올린다)
        ReleaseAfterUpload, ///< 그리기만 하는 파일 메시 — GPU 에 올린 뒤 CPU 정점을 놓고, 장치가 바뀌면 파일을 다시 읽어 올린다
    };

    /**
     * @class Mesh
     * @brief 인덱스 삼각형 메시입니다 — 고유 정점(위치, 노멀, UV, 색)과 삼각형마다 정점 번호 셋(uint32)입니다. GPU 정점 버퍼는 렌더 프록시(`getRenderData`)가 든다.
     * @details 언리얼 · 유니티 · Godot 과 같이 모든 메시가 인덱스를 가진다(색인 없는 모드는 없다). 구간 · LOD 는 인덱스 범위이고, 스킨 · 모프 · VAT 는 고유 정점 번호다.
     */
    REFLECT( DevReflect )
    class SW_API Mesh final
    {
    public:
        /**
         * @class CPUView
         * @brief 메시의 CPU 정점을 읽는 접근 토큰입니다 — `Mesh::getCPUView` 만 만든다. CPU 정점(LOD 0 · 낮은 단계)을 읽는 길은 이것 하나다.
         * @details `Keep` 이 아닌 메시에서 받은 토큰은 아직 놓기 전이어도 빈 배열을 돌려준다(`getCPUView` 가 오류를 남겼다) — 놓인 정점을 조용히 읽는 길도, 놓는 때에 기대는 길도 없다.
         *          토큰은 메시를 소유하지 않는다 — 그 자리에서 쓰고 들고 다니지 않는다(돌려준 배열의 수명은 메시와 같다).
         */
        class SW_API CPUView final
        {
        public:
            /** @brief `Mesh::getCPUView` 만 만든다(열쇠). @p pMesh 는 `Keep` 이 아니면 nullptr 입니다. */
            CPUView( const OwnerKey<Mesh>&, const Mesh* pMesh )
                : _pMesh{ pMesh }
            {
            }

            /** @brief CPU 고유 정점(LOD 0)입니다. GPU 업로드 뒤에도 원본이 남아 있다(`MeshCPUAccess::Keep`). */
            const vector<MeshVertex>& getVertices() const;
            /**
             * @brief 지금 모양의 LOD 0 정점입니다(피킹 · 내비). 게임 스레드만 부른다 — 동적 메시(`Mesh::setDynamicVertices`)에서는 갈아 끼우는 벌을 읽는다.
             *        동적이 아니면 `getVertices` 와 같다. `getVertices` 는 동적 메시에서도 처음 정점(GPU 모프의 레스트)이라 어느 스레드에서나 읽는다.
             * @param scratch 원천 위치만 든 벌(`Mesh::setDynamicPositions`)이면 처음 정점에 지금 위치를 넣어 여기에 담고 이것을 돌려준다(노멀 · 탄젠트는 GPU 가 구하므로 처음 값이다). 그 밖에는 건드리지 않는다.
             */
            const vector<MeshVertex>& getCurrentVertices( vector<MeshVertex>& scratch ) const;
            /** @brief LOD 1 이상의 CPU 정점을 단계 순서로 이은 것입니다. GPU 업로드가 LOD 0 뒤에 붙인다. */
            const vector<MeshVertex>& getLODVertices() const;
            /** @brief CPU 정점을 읽을 수 있으면(메시가 `Keep`) true 입니다. */
            bool isAvailable() const { return _pMesh != nullptr; }

        private:
            const Mesh* _pMesh; ///< `Keep` 이 아니면 nullptr
        };

        REFLECT_BODY( DevReflect );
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
         * @brief 고유 정점과 인덱스를 설정합니다. 탄젠트는 받은 값을 버리고 `MeshTangentBuilder::computeTangents` 로 다시 구합니다.
         * @details 인덱스 수가 3 의 배수이고 번호가 정점 수보다 작아야 한다 — 아니면 오류를 남기고 메시를 비운 채 false 다.
         */
        [[nodiscard]] bool setGeometry( vector<MeshVertex>&& listVertex, vector<uint32>&& listIndex );
        /**
         * @brief 탄젠트가 이미 들어 있는 고유 정점과 인덱스를 그대로 설정합니다(`.mesh` 를 읽은 값, 다른 메시의 사본). 검사는 `setGeometry` 와 같습니다.
         * @details 정점 수가 바뀌면 스킨 · 모프 타깃을, 인덱스 수가 바뀌면 구간을 뗀다(옛 번호 · 범위가 새 기하 밖을 가리킨다). 실패로 비운 메시도 같다.
         */
        [[nodiscard]] bool setGeometryWithTangents( vector<MeshVertex>&& listVertex, vector<uint32>&& listIndex );
        void               setVertices( vector<MeshVertex>&& listVertex );
        /**
         * @brief 삼각형 목록 정점을 탄젠트를 구한 뒤 합쳐(`MeshTangentBuilder::weldTriangleList`) 설정합니다. 정점마다의 스킨 · 모프를 뒤따라 붙이지 않는 생산자(도형 · 지형 · 물)가 씁니다.
         * @details 정점 번호가 바뀌므로, 삼각형 목록 순서로 스킨 · 모프를 만든 생산자는 `setVertices` 를 쓴다.
         */
        void setTriangleListWelded( vector<MeshVertex> listTriangleVertex );
        /**
         * @brief CPU 정점을 읽는 접근 토큰입니다(`CPUView` — CPU 정점의 유일한 입구). `Keep` 이 아니면 오류를 남기고 빈 토큰을 돌려준다.
         */
        [[nodiscard]] CPUView getCPUView() const;
        /** @brief CPU 정점을 업로드 뒤에도 쥐는가입니다. `Keep` 이면 `getCPUView` 로 읽을 수 있다. */
        MeshCPUAccess getCPUAccess() const { return _cpuVertices.getAccess(); }
        /** @brief 이 메시를 읽은 `.mesh` 의 에셋 id 입니다. 절차 메시는 비어 있다. */
        const AssetID& getSourceAsset() const { return _cpuVertices.getSourceAsset(); }
        /** @brief `getSourceAsset` 의 해시(FNV1a64, 대소문자 무시)입니다. 절차 메시는 0 입니다. 실행과 무관해 불투명 배치 정렬이 메시 사이 차례를 이것으로 정한다. */
        uint64 getSourceAssetHash() const { return _cpuVertices.getSourceAssetHash(); }
        /** @brief CPU 정점을 지금 쥐고 있으면 `Keep` 으로 바꾸고 true 입니다. 이미 놓았으면 바꾸지 않고 false 입니다(파일을 다시 읽는 것은 `retainCPUVertices`). 어느 스레드에서 불러도 된다. */
        [[nodiscard]] bool tryRetainCPUVertices();
        /**
         * @brief CPU 정점을 `Keep` 으로 바꿉니다. 이미 놓았으면 원본 파일(`getSourceAsset`)을 다시 읽어 되돌립니다(디스크 읽기, 메시 캐시의 로드 단계가 부른다).
         * @return 파일을 읽지 못하거나 파일의 정점 수가 올린 것과 다르면(디스크에서 바뀌었고 아직 다시 읽지 않았다) 오류를 남기고 false 입니다.
         */
        [[nodiscard]] bool retainCPUVertices();
        /** @brief 지금 쥔 CPU 정점(LOD 0 + 낮은 단계)의 바이트입니다(메모리 보고). 놓았으면 0 입니다. */
        uint64 getCPUVertexBytes() const { return _cpuVertices.getByteCount(); }
        /** @brief 삼각형마다 정점 번호 셋입니다(LOD 0). */
        const vector<uint32>& getIndices() const { return _listIndex; }
        /** @brief LOD 0 의 인덱스 수입니다(삼각형 수 × 3). */
        uint32 getIndexCount() const { return static_cast<uint32>( _listIndex.size() ); }

        /**
         * @brief 이 메시의 정점을 GPU 가 변형해도 되는지 표시합니다(기본은 꺼짐).
         * @details 유니티의 `Mesh.vertexBufferTarget |= Raw` 옵트인에 해당한다. 켠 메시만 모프 풀에
         *          들어간다. 모두 넣으면 풀이 쓸데없이 커지고, 예산을 넘긴 메시는 어차피 레스트로 그려진다.
         * @note GPU 쪽 변형은 CPU 사본(`CPUView::getVertices`)에 반영되지 않는다. 유니티 문서도 같은 주의를 준다.
         *       CPU 는 레스트 포즈만 안다(피킹과 바운드는 그 값을 본다).
         */
        void setGPUMorphEnabled( bool bEnabled );
        /** @brief GPU 모프를 요청했는지 반환합니다. */
        bool isGPUMorphEnabled() const { return _bGPUMorph != SW_FALSE; }
        /**
         * @brief 모프 컴퓨트가 위치에서 노멀 · 탄젠트를 다시 구하게 합니다(천). GPU 모프도 함께 켭니다. 첫 `setDynamicVertices` 앞에서 부릅니다.
         * @details 동적 메시라고 다 그런 것은 아니다 — 모디파이어 미리보기는 정점 색만 갱신하는 동적 메시이고 노멀은 변형 프로그램이 만든다.
         */
        void enableGPUNormalRebuild();
        /** @brief `enableGPUNormalRebuild` 를 부른 동적 메시면 true 입니다. */
        bool isGPUNormalRebuild() const { return _bGPUNormalRebuild != SW_FALSE && isDynamic(); }

        /**
         * @brief 동적 메시(천 같은 시뮬레이션 결과)의 정점을 넣습니다(언리얼 `UpdateMeshSection` · 유니티 `Mesh.SetVertices` 자리). 게임 스레드만 부릅니다.
         * @details 첫 호출은 기하를 만들고(@p listFirstIndex 를 비우면 삼각형 목록) 메시를 동적으로 바꾼다. 뒤 호출의 @p listFirstIndex 는 보지 않는다. 그 뒤로는 내용 토큰 · 인덱스 · 버퍼를 그대로 두고 정점과 경계만 다른 벌(`MeshDynamicVertices`)로
         *          바꿔 끼운다. @p listVertex 는 벌에 베끼고 벌은 아무도 쥐지 않은 것을 되쓴다 — 되풀이해 부르는 쪽은 목록을 멤버로 두고 다시 채우면 갱신에 할당이 없다.
         *          렌더 스레드는 Mesh 의 정점을 읽지 않고 스냅샷이 붙든 벌을 정점 풀의 같은 구간(풀 밖이면 자기 정점 버퍼)에 덮어 올린다.
         *          UV 밀도 · 평균 변 길이는 첫 기하의 값이다. 동적 메시는 업로드 큐(`GPUUploadQueue`)에 넣지 않는다.
         *          동적 메시는 `setGeometry` · `setSkin` · `setLODs` 를 거절한다(렌더 스레드가 첫 기하를 읽는다).
         *          탄젠트는 갱신마다 `MeshTangentBuilder::computeTangents` 와 비트까지 같은 값이다. 어느 정점끼리 묶이는지(위상)가 앞 갱신과 같으면 그때 세운 정점 순서를 다시 써 정렬하지 않는다
         *          (언리얼 · 유니티의 동적 메시처럼 인덱스 버퍼는 한 번 받고 정점만 갈아 끼운다).
         *          `enableGPUNormalRebuild` 를 부른 동적 메시는 여기서 탄젠트를 구하지 않는다 — 모프 컴퓨트가 위치에서 노멀 · 탄젠트를 다시 구한다(`GPUDeformPool` "동적 메시"). 면이 정점을 나눠 쓰는 인덱스 메시라야 한다.
         *          컴퓨트는 탄젠트 w(손잡이 · 이음매 표시)를 구하지 않고 첫 기하의 값을 쓴다. 첫 호출의 모든 정점이 w 를 채웠으면 그대로 쓰고, 0 이 있으면 첫 호출만 `computeTangents` 를 돈다.
         *          갱신(첫 호출 밖)의 탄젠트 · 경계 계산은 워커에 넘기고 돌아온다. 결과를 읽는 함수(`getDynamicVertices` · 경계 · `CPUView::getCurrentVertices`)가 스스로 기다린다.
         * @return 정점이 비었거나, 첫 호출의 인덱스(비우면 정점 목록)가 온전한 삼각형이 아니거나, 이미 동적인 메시와 수가 다르거나, 처음 바꾸는 메시가 `Keep` 이 아니거나 스킨이 있으면 false 이고 메시는 그대로다.
         */
        [[nodiscard]] bool setDynamicVertices( const vector<MeshVertex>& listVertex, vector<uint32>&& listFirstIndex = {} );
        /**
         * @brief 이미 동적인 메시(`enableGPUNormalRebuild`)의 갱신을 시뮬레이션이 낸 위치만으로 합니다. 정점으로 펴기(메시 공간으로 옮기기 · 노멀 · 탄젠트)는 모프 컴퓨트가 한다. UV · 색은 첫 기하의 값이다.
         * @details 정점 i 의 위치는 `listPosition[i % 수]` 를 @p positionToMesh 로 옮긴 것이다(양면 천은 앞 · 뒷면이 격자 하나를 나눠 쓴다). GPU 에는 이 위치만 올라간다.
         *          경계는 CPU 가 구한다. 게임 스레드의 컬링 · LOD · 레이 피킹이 같은 프레임에 읽어 GPU 결과를 기다릴 수 없다.
         *          부른 스레드가 그 자리에서 마친다. 메시 하나의 일이 태스크 하나를 내고 워커를 깨우는 비용보다 작다 — 여럿이면 부르는 쪽이 병렬 for 로 나눈다(`ClothComponent`).
         *          게임 스레드와 그 병렬 본문(메시마다 한 스레드)이 부른다.
         * @return 노멀을 GPU 가 구하는 동적 메시가 아니거나, 위치가 비었거나, 정점 수가 위치 수의 배수가 아니면 false 이고 메시는 그대로다.
         */
        [[nodiscard]] bool setDynamicPositions( const vector<float3>& listPosition, const float4x4& positionToMesh );
        /** @brief 동적 메시(`setDynamicVertices`)면 true 입니다. */
        bool isDynamic() const { return _dynamic.isActive(); }
        /** @brief 지금 벌입니다(동적 메시가 아니면 nullptr). 넘긴 갱신이 돌고 있으면 기다립니다. 게임 스레드와 그 병렬 본문만 부릅니다. */
        const shared_ptr<const MeshDynamicVertices>& getDynamicVertices() const;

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
        bool hasSkin() const { return _skinBinding.hasSkinFor( _listSkinVertex.size(), getVertexCount() ); }
        /** @brief 메시가 쓰는 본 수(팔레트 길이)입니다. 스킨이 없으면 0 입니다. */
        uint32 getSkinBoneCount() const { return _skinBinding.getBoneCount(); }
        /** @brief 역 바인드와 본 배치 지문입니다. 스킨이 없으면 비어 있습니다. */
        const MeshSkinBinding& getSkinBinding() const { return _skinBinding; }
        /**
         * @brief 모프 타깃(블렌드 셰이프)을 설정합니다. 내용 번호가 바뀝니다. 정점 번호가 범위 밖인 차이가 있거나 CPU 정점을 이미 놓았으면 오류를 남기고 타깃을 비운 채 false 입니다.
         * @details 타깃은 GPU 스키닝 컴퓨트가 스키닝 앞에 가중치만큼 더한다(모프 풀의 원본 데이터이며 사본은 공유한다). 가중치는 메시가 아니라 그리는 유닛이 낸다.
         *          그래서 모프 타깃이 있는 메시는 스킨 구간으로 간다(스킨이 없으면 임포트가 고정 본 하나를 준다).
         */
        [[nodiscard]] bool setMorphTargets( vector<MeshMorphTarget> listTarget );
        /**
         * @brief 구간을 설정합니다. 구간은 인덱스 범위 안이고 3 의 배수이며 이름이 겹치지 않아야 합니다 — 아니면 오류를 남기고 구간을 비운 채 false 입니다.
         *        인덱스가 0 인 구간은 이름은 있되 그릴 것이 없는 구간입니다(외형 조립이 덮인 삼각형을 모두 뺀 구간 — 그 구간 컴포넌트는 아무것도 그리지 않는다).
         * @details 올리기 전이면 내용 번호는 바꾸지 않는다. 올린 뒤에 새 구간을 주면 버퍼를 놓고 새 번호를 받는다(깊이 전용 인덱스가 구간 경계를 따른다 — `MeshRenderData::getDepthIndexOffset`). 그리는 범위는 배치 키라 다음 수집이 다시 나눈다.
         *          LOD 가 있으면 빈 목록만 받고, 그때 단계의 구간 범위(`MeshLOD::_listSectionRange`)도 함께 비운다 — 구간 수와 범위 수가 늘 같다.
         */
        [[nodiscard]] bool setSections( vector<MeshSection> listSection );
        /** @brief 구간들입니다. 비면 구간이 없는 메시(전체가 하나)입니다. */
        const vector<MeshSection>& getSections() const { return _listSection; }
        /**
         * @brief 낮은 상세 단계(LOD 1 이상)를 설정합니다. 정점은 탄젠트가 든 값이어야 합니다(`.mesh` 를 읽은 값 — 쓰기가 단계마다 `MeshTangentBuilder::computeTangents` 로 구했다).
         * @details 단계마다 정점이 있고 인덱스 수가 0 이 아닌 3 의 배수이며 번호가 그 단계 정점 안이고, 오차는 0 이상 유한하며 단계가 낮아질수록 작아지지 않아야 한다. 정점 애니메이션이 있는 메시는
         *          LOD 를 받지 않는다. 구간 있는 메시는 단계마다 구간 범위(`MeshLODLevel::_listSectionRange`, 구간 순서 · 수가 LOD 0 과 같다)를 받는다 — 구간을 먼저 설정한다.
         *          모프 타깃이 있는 메시도 받지만 낮은 단계 정점은 모프 차이가 없다(먼 캐릭터의 표정은 보이지 않는다. 언리얼도 낮은 LOD 의 모프 타깃을 덜어 낸다). 스킨드 메시는 받는다. 단계마다 스킨 정점(`MeshLODLevel::_listSkinVertex`)이 정점과 같은 길이로 오고 뼈 번호가 `getSkinBoneCount` 안이어야 하며,
         *          스킨 없는 메시의 단계는 스킨이 없어야 한다(그래서 스킨을 먼저 설정한다 — `setSkin` 은 LOD 를 뗀다). GPU 스키닝은 LOD 0 뒤의 낮은 단계 정점도 변형한다.
         *          어기면 오류를 남기고 LOD 를 비운 채 false 입니다. 빈 목록은 LOD 를 뗀다.
         *          CPU 정점(`CPUView::getVertices`)은 LOD 0 그대로다 — 물리 · 내비 · 피킹은 LOD 를 보지 않는다. 내용 번호가 바뀐다(정점 풀이 다시 올린다).
         */
        [[nodiscard]] bool setLODs( vector<MeshLODLevel> listLevel );
        /** @brief LOD 1 이상의 범위입니다(그릴 흐름 기준). 비면 LOD 0 하나입니다. */
        const vector<MeshLOD>& getLODs() const { return _lods.getLevels(); }
        /** @brief LOD 단계 수입니다(LOD 0 포함, 1 이상). */
        uint32 getLODCount() const { return 1u + static_cast<uint32>( getLODs().size() ); }
        /** @brief LOD 1 이상의 인덱스를 단계 순서로 이은 것입니다. 값은 정점 흐름(LOD 0 뒤에 낮은 단계 정점) 번호입니다. */
        const vector<uint32>& getLODIndices() const { return _lods.getIndices(); }
        /** @brief LOD 1 이상 정점의 본 영향을 `getLODVertices` 와 같은 순서로 이은 것입니다. 스킨드 메시만 가지며 아니면 비어 있습니다. GPU 스키닝이 LOD 0 의 스킨 뒤에 붙입니다. */
        const vector<MeshSkinVertex>& getLODSkinVertices() const { return _lods.getSkinVertices(); }
        /** @brief 그릴 정점 흐름의 길이입니다(LOD 0 + 낮은 단계). 정점 풀 · 정점 버퍼가 이만큼 올린다. */
        uint32 getDrawVertexCount() const { return _cpuVertices.getVertexCount() + _cpuVertices.getLODVertexCount(); }
        /** @brief 그릴 인덱스 흐름의 길이입니다(LOD 0 + 낮은 단계). */
        uint32 getDrawIndexCount() const { return static_cast<uint32>( _listIndex.size() + getLODIndices().size() ); }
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
        /** @brief 구워 온 용접 번호 표입니다. 스킨드 `.mesh` 를 읽은 메시와 거기서 뜬 사본(`inheritWeldTable`)만 가지며, 기하나 모프 타깃을 바꾸면 비웁니다(옛 번호가 새 정점과 맞지 않는다). */
        const MeshWeldTable& getWeldTable() const { return _weldTable; }
        /**
         * @brief 이 메시의 정점이 모두 @p source 의 정점을 옮겨 온 것일 때 원본의 용접 번호 표를 이 메시의 번호로 옮겨 겁니다. 원본에 표가 없으면 비웁니다.
         * @details 기하 · 모프를 다 건 뒤에 부른다(둘 다 표를 비운다). 번호는 이 메시의 정점 순서로 다시 매긴다.
         * @param listNewIndex @p source 의 정점마다 이 메시의 정점 번호입니다. 옮기지 않은 정점은 `constant::InvalidIndex::kUint32` 입니다.
         */
        void inheritWeldTable( const Mesh& source, const vector<uint32>& listNewIndex );

        /**
         * @brief 정점 애니메이션 테이블(VAT)을 설정합니다. 설정한 메시는 스키닝 대신 정점 셰이더가 테이블을 인스턴스마다의 시각으로 읽습니다(먼 군중). 내용 번호가 바뀝니다.
         * @details 테이블은 같은 원본과 같은 클립을 쓰는 모든 캐릭터가 공유한다(메시 객체 하나이므로 배치 하나, 드로우 하나다). 스킨은 설정하지 않는다.
         */
        void setVertexAnimation( shared_ptr<const MeshVertexAnimation> animation );
        /** @brief 정점 애니메이션 테이블입니다. 없으면 nullptr 입니다. */
        const MeshVertexAnimation* findVertexAnimation() const { return _vertexAnimation.get(); }
        /** @brief 정점 개수(LOD 0)를 반환합니다. CPU 정점을 놓았어도 그대로다. */
        uint32 getVertexCount() const { return _cpuVertices.getVertexCount(); }
        /**
         * @brief 경계 상자 중심(`getLocalBoundsCenter`)에서 가장 먼 정점까지의 거리입니다(상자 중심 경계 구의 반지름). `setVertices` 가 구합니다.
         * @details 언리얼 `FBoxSphereBounds` 처럼 구의 중심은 원점이 아니라 상자 중심이다 — 발밑 피벗 캐릭터를 원점 중심 구로 감싸면 반지름이 키만큼이라
         *          LOD 화면 크기가 두 배, 컬링 구가 몇 배로 부푼다. 컴포넌트의 경계(`MeshComponent::tryGetWorldBounds`)와 GPU 컬링이 이 구를 쓴다.
         */
        float32 getBoundingRadius() const { return getBounds()._radius; }
        /**
         * @brief UV 밀도 — UV 한 단위가 덮는 메시 공간 길이(면적 가중 평균의 제곱근 `sqrt( Σ 면적 / Σ UV 면적 )`)입니다. `setVertices` 가 경계와 함께 구합니다. UV 가 없으면 0 입니다.
         * @details 텍스처 밉 스트리밍의 우선도가 쓴다 — 화면에서 같은 크기라도 UV 를 촘촘히 펼친(타일링한) 메시는 텍스처의 위쪽 밉이 더 필요하다(언리얼 텍스처 스트리밍 빌드의 UV density 와 같은 값).
         *          경계 반지름처럼 정점에서 바로 구한다 — 파일 · 내장 도형 · 절차 메시 · 조각 모두 같은 한 함수(`computeUVDensity`)를 거친다.
         */
        float32 getUVDensity() const { return _uvDensity; }
        /**
         * @brief 평균 변 길이(메시 공간) — 평균 넓이 정삼각형의 변입니다. `setVertices` 가 UV 밀도와 함께 구합니다. 삼각형이 없으면 0 입니다.
         * @details 머티리얼 변위가 원래 꼭짓점의 높이 밉을 고를 때 쓴다 — 꼭짓점을 나누는 패치마다 변이 달라, 메시 하나에 같은 값이어야 틈이 없다(material_displacement.hlsli `Displacement::computeVertexHeightMipLevel`).
         */
        float32 getMeanEdgeLength() const { return _meanEdgeLength; }
        /** @brief 메시 공간 경계 상자의 중심입니다(경계 구의 중심). 정점이 없으면 원점입니다. */
        const float3& getLocalBoundsCenter() const { return getBounds()._center; }
        /** @brief 메시 공간의 축 정렬 경계(최소)입니다. 정점이 없으면 원점입니다. `setVertices` 가 구합니다. */
        const float3& getLocalBoundsMin() const { return getBounds()._min; }
        /** @brief 메시 공간의 축 정렬 경계(최대)입니다. */
        const float3& getLocalBoundsMax() const { return getBounds()._max; }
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
        /**
         * @class CPUVertices
         * @brief CPU 정점(LOD 0 과 낮은 단계)의 보관입니다 — 쥐는가(`MeshCPUAccess`) · 놓기 · 원본 파일에서 되읽기와 그 잠금을 갖는다.
         * @details 놓기 · 되읽기 · `Keep` 으로 바꾸기는 잠금 안에서 한 번에 하나만 한다. 정점을 읽는 쪽은 잠그지 않는다 — `Keep` 이 되면 다시 바뀌지 않는다.
         *          정점 수는 정점을 놓아도 남는다(그리기 · 되읽은 파일의 검사가 본다).
         */
        class CPUVertices final
        {
        public:
            CPUVertices( MeshCPUAccess access, AssetID sourceAsset ) noexcept;

            MeshCPUAccess getAccess() const { return _access.load( std::memory_order_acquire ); }
            /** @brief CPU 정점을 지금 쥐고 있으면 true 입니다. */
            bool                      isHeld() const { return _bHeld.load( std::memory_order_acquire ) != SW_FALSE; }
            const AssetID&            getSourceAsset() const { return _sourceAsset; }
            uint64                    getSourceAssetHash() const { return _sourceAssetHash; }
            const vector<MeshVertex>& getVertices() const { return _listVertex; }
            const vector<MeshVertex>& getLODVertices() const { return _listLODVertex; }
            uint32                    getVertexCount() const { return _vertexCount; }
            uint32                    getLODVertexCount() const { return _lodVertexCount; }
            /** @brief 지금 쥔 정점의 바이트입니다. 놓았으면 0 입니다. */
            uint64 getByteCount() const { return isHeld() ? static_cast<uint64>( _vertexCount + _lodVertexCount ) * sizeof( MeshVertex ) : 0u; }

            /** @brief LOD 0 정점을 새 내용으로 바꿉니다. 쥔 상태가 된다(`ReleaseAfterUpload` 면 올린 뒤 다시 놓는다). */
            void setVertices( vector<MeshVertex>&& listVertex );
            /** @brief LOD 0 정점을 비웁니다(기하가 틀린 메시). 쥐고 있는가는 바꾸지 않는다. */
            void clearVertices();
            /** @brief 낮은 단계 하나의 정점을 뒤에 잇습니다. */
            void appendLODVertices( const vector<MeshVertex>& listVertex );
            /** @brief 낮은 단계 정점을 모두 비웁니다. */
            void clearLODVertices();

            /** @brief `Mesh::tryRetainCPUVertices` 의 몸통입니다. */
            [[nodiscard]] bool tryRetain();
            /** @brief 스킨 · 모프처럼 CPU 정점이 있어야 하는 값을 걸 때 `Keep` 으로 바꿉니다. 이미 놓았으면 오류를 남기고 false 입니다(그 값은 걸지 않는다). */
            [[nodiscard]] bool tryRetainFor( const utf8* pWhy );
            /** @brief `Mesh::retainCPUVertices` 의 몸통입니다. */
            [[nodiscard]] bool retain();
            /** @brief (업로드 직전) CPU 정점이 있게 합니다 — 놓았으면(장치 교체) 원본 파일을 다시 읽습니다. 읽지 못하면 오류를 남기고 false 입니다. */
            [[nodiscard]] bool ensureLoaded();
            /** @brief (업로드 뒤) `ReleaseAfterUpload` 면 CPU 정점을 놓습니다. */
            void release();

        private:
            /** @brief 원본 파일에서 정점을 다시 채웁니다(잠금 `_mutex` 안에서 부른다). */
            [[nodiscard]] bool reload();

        private:
            vector<MeshVertex>    _listVertex;
            vector<MeshVertex>    _listLODVertex; ///< 낮은 단계 정점을 단계 순서로 이은 것
            uint32                _vertexCount{ 0 };
            uint32                _lodVertexCount{ 0 };
            AssetID               _sourceAsset;          ///< 되읽을 `.mesh`(절차 메시는 비어 있다)
            uint64                _sourceAssetHash{ 0 }; ///< `Mesh::getSourceAssetHash`
            mutex                 _mutex;                ///< 놓기 · 되읽기 · `Keep` 으로 바꾸기를 한 번에 하나만 한다
            atomic<MeshCPUAccess> _access;               ///< `Keep` 이 되면 다시 바뀌지 않는다(읽는 쪽이 잠그지 않는 까닭)
            atomic<uint8>         _bHeld{ SW_TRUE };     ///< 정점을 지금 쥐고 있는가
        };

        /**
         * @class LODChain
         * @brief 낮은 상세 단계(LOD 1 이상)의 그릴 범위 · 인덱스 · 스킨을 단계 순서로 이은 것입니다(정점은 `CPUVertices` 가 든다). 번호는 그릴 흐름 기준이다 — LOD 0 뒤에 이어진다.
         * @details 메시를 모른다. 구간 · 스킨이 LOD 0 과 맞는지는 메시가 보고(`Mesh::setLODs`), 삼각형 · 오차의 순서는 여기서 본다.
         */
        class LODChain final
        {
        public:
            const vector<MeshLOD>&        getLevels() const { return _listLevel; }
            const vector<uint32>&         getIndices() const { return _listIndex; }
            const vector<MeshSkinVertex>& getSkinVertices() const { return _listSkinVertex; }
            /** @brief 마지막 단계의 단순화 오차입니다. 단계가 없으면 0 입니다. */
            float32 getLastError() const { return _listLevel.empty() ? 0.0f : _listLevel.back()._error; }

            /** @brief 단계를 비우고, 다음 단계가 그릴 흐름의 @p firstVertex · @p firstIndex 부터 이어지게 합니다(LOD 0 의 수). */
            void start( uint32 firstVertex, uint32 firstIndex );
            void clear();
            /**
             * @brief 단계 하나를 끝에 잇습니다. 정점은 가져가지 않습니다(부르는 쪽이 `CPUVertices` 로 옮긴다).
             * @return 인덱스가 온전한 삼각형이 아니거나, 번호가 그 단계 정점 밖이거나, 오차가 유한하지 않거나 앞 단계보다 작으면 false 이고 아무것도 바꾸지 않습니다.
             */
            [[nodiscard]] bool tryAppend( MeshLODLevel& inoutLevel );
            /** @brief 단계마다의 구간 범위를 비웁니다(메시의 구간을 뗄 때). */
            void clearSectionRanges();
            /** @brief 모든 단계를 본 0 하나에 가중치 1 로 묶습니다. @p lodVertexCount 는 낮은 단계 정점 수의 합입니다. */
            void bindToSingleBone( size_t lodVertexCount );

        private:
            vector<MeshLOD>        _listLevel;
            vector<uint32>         _listIndex;
            vector<MeshSkinVertex> _listSkinVertex;
            uint32                 _nextVertex{ 0 }; ///< 다음 단계의 정점 흐름 안 시작
            uint32                 _nextIndex{ 0 };  ///< 다음 단계의 인덱스 흐름 안 시작
        };

        /**
         * @class DynamicGeometry
         * @brief 동적 메시(`Mesh::setDynamicVertices`)의 지금 벌과, 그 벌을 만드는 워커 일입니다.
         * @details 넘긴 갱신(`launchUpdate`)은 워커에서 돌고 벌을 읽는 함수가 기다린다. 넘기기는 게임 스레드만, 그 자리 갱신(`updatePositions`)은 게임 스레드와 그 병렬 본문이 메시마다 한 스레드로, 읽기는 게임 스레드와 그 병렬 본문이 한다(여럿이 함께 기다려도 된다). `isActive` 는 렌더 스레드도 읽는다.
         */
        class DynamicGeometry final
        {
        public:
            DynamicGeometry();
            /** @brief 넘긴 갱신을 기다립니다. */
            ~DynamicGeometry();
            DynamicGeometry( const DynamicGeometry& )            = delete;
            DynamicGeometry& operator=( const DynamicGeometry& ) = delete;

            /** @brief 동적 메시면 true 입니다. 한 번 켜지고 바뀌지 않는다(렌더 스레드도 읽는다). */
            bool isActive() const { return _bActive != SW_FALSE; }
            /** @brief 지금 벌입니다. 넘긴 갱신이 돌고 있으면 기다립니다. */
            const shared_ptr<const MeshDynamicVertices>& getVertices() const;

            /** @brief 동적으로 바꾸고 첫 벌을 @p listVertex(메시의 첫 기하)의 사본으로 둡니다. */
            void start( const vector<MeshVertex>& listVertex, const MeshBounds& bounds );
            /**
             * @brief 정점을 벌에 베낀 뒤 탄젠트 · 경계를 구해 바꿔 끼우는 일을 워커에 넘깁니다(작업 풀이 없으면 그 자리에서 한다). 앞 갱신이 돌고 있으면 먼저 기다립니다.
             * @details 탄젠트는 묶음이 앞 갱신과 같으면 정렬하지 않는다(`MeshTangentBuilder::computeTangentsAndReuseOrder`).
             * @param listIndex 첫 기하의 인덱스입니다. 넘긴 일이 빌려 읽으므로 메시와 수명이 같아야 한다.
             */
            void launchUpdate( const vector<MeshVertex>& listVertex, const vector<uint32>& listIndex, bool bComputeTangents );
            /** @brief 원천 위치만 든 벌을 부른 스레드에서 채워 바꿔 끼웁니다. 넘긴 앞 갱신이 돌고 있으면 먼저 기다립니다. */
            void updatePositions( const vector<float3>& listPosition, const float4x4& sourceToMesh );

        private:
            struct UpdateJob; ///< 태스크 그룹 · 넘긴 벌 · 작업 목록. 정의는 Mesh.cpp(헤더가 TaskHandle.h 를 끌지 않는다)

            void wait() const;
            /** @brief 넘긴 갱신의 몸통입니다(워커, 작업 풀이 없으면 넘긴 스레드). 읽는 것은 넘긴 입력과 첫 기하의 인덱스, 쓰는 것은 넘긴 벌 · 작업 목록 · 지금 벌뿐이다. */
            void runUpdate();

        private:
            unique_ptr<UpdateJob>                 _job; ///< 동적으로 바꿀 때 만든다. 정적 메시는 널이다
            shared_ptr<const MeshDynamicVertices> _pVertices;
            SharedReusePool<MeshDynamicVertices>  _verticesPool; ///< 갱신이 되쓰는 벌. 렌더 스냅샷 · 지금 벌이 쥔 것은 내지 않는다(정착하면 할당이 없다)
            uint8                                 _bActive{ SW_FALSE };
        };

        /** @brief 지금 모양의 경계입니다. 동적 메시면 지금 벌의 것이라 넘긴 갱신이 돌고 있으면 기다립니다. */
        const MeshBounds& getBounds() const { return isDynamic() ? getDynamicVertices()->_bounds : _bounds; }
        /** @brief 강체 스킨 원본 한 벌을 새로 짓습니다(`getOrCreateRigidSkinSource` 의 캐시가 없을 때 부른다). */
        static shared_ptr<Mesh> createRigidSkinSource( const Mesh& source );
        /** @brief 낮은 단계를 뗍니다(정점 · 스킨이 바뀌어 옛 단계가 맞지 않을 때). */
        void clearLODs();
        /** @brief 올린 버퍼가 있으면 놓고 새 내용 번호를 받습니다 — 다음 올리기가 깊이 전용 인덱스를 지금 값으로 다시 짓고 정점 풀이 다시 채웁니다. 올리기 전이면 아무것도 하지 않습니다. */
        void discardUpload();
        /** @brief 동적 메시면 @p pWhat 을 걸 수 없다고 남기고 true 입니다. */
        [[nodiscard]] bool rejectDynamicChange( const utf8* pWhat ) const;
        /**
         * @brief LOD 사슬의 마지막 단계인 팔면체 임포스터를 겁니다(`.mesh` 의 `IMPO` 덩어리, 메시 캐시가 건다). 프레임 수 0 은 떼기이고, 칸이 틀렸으면(`MeshImpostor::isValid`) 오류를 남기고 뗀다.
         * @details 그리는 쪽은 식생이다(`FoliageComponent` 가 먼 셀을 임포스터 쿼드로 바꿔 그린다 — 언리얼 HLOD · SpeedTree 빌보드 단계 자리). 정점 · 내용 번호는 그대로다.
         */
        void setImpostor( const MeshImpostor& impostor );
        /** @brief `.mesh` 파일 @p sourceAsset 에서 읽어 채울 빈 메시를 만듭니다. `ReleaseAfterUpload` 면 GPU 에 올린 뒤 CPU 정점을 놓고 필요할 때 이 파일을 다시 읽는다(메시 캐시가 부른다). */
        FUNCTION( TestCallable )
        static shared_ptr<Mesh> createForAsset( const AssetID& sourceAsset, MeshCPUAccess cpuAccess );

    private:
        friend class MeshRenderData; // GPU 에 올리는 쪽 — 올릴 때 읽고 올린 뒤 놓는다
        CPUVertices _cpuVertices;
        /// @brief getIndices 를 참고하세요. 수는 3 의 배수이고 번호는 LOD 0 정점 안입니다.
        vector<uint32> _listIndex;
        /// @brief setSkin 을 참고하세요. 비어 있거나 LOD 0 정점과 길이가 같습니다.
        vector<MeshSkinVertex> _listSkinVertex;
        /// @brief setSkin 을 참고하세요. 비어 있으면 스킨이 없습니다.
        MeshSkinBinding _skinBinding;
        /// @brief setMorphTargets 를 참고하세요.
        vector<MeshMorphTarget> _listMorphTarget;
        /// @brief getWeldTable 을 참고하세요. replaceContent 가 겁니다.
        MeshWeldTable _weldTable;
        /// @brief setSections 를 참고하세요.
        vector<MeshSection> _listSection;
        /// @brief setLODs 를 참고하세요.
        LODChain _lods;
        /// @brief setImpostor 를 참고하세요.
        MeshImpostor _impostor;
        /// @brief setVertexAnimation 을 참고하세요.
        shared_ptr<const MeshVertexAnimation> _vertexAnimation;
        /// @brief 첫 기하의 경계입니다. setVertices 가 구합니다. 읽을 때는 `getBounds` 를 지난다(동적 메시는 벌마다 다르다).
        MeshBounds _bounds{};
        /// @brief getUVDensity 를 참고하세요. setVertices 가 경계와 함께 구합니다.
        float32 _uvDensity{ 0.0f };
        /// @brief getMeanEdgeLength 를 참고하세요. setVertices 가 함께 구합니다.
        float32 _meanEdgeLength{ 0.0f };
        /// @brief getContentID 를 참고하세요. 만들 때와 setVertices 때 새로 받습니다.
        IdentityToken _contentID{ IdentityToken::make() };
        /// @brief setDynamicVertices 를 참고하세요.
        DynamicGeometry _dynamic;
        /// @brief setGPUMorphEnabled 를 참고하세요. 이 메시가 모프 풀에 들어갈지 여부입니다.
        uint8 _bGPUMorph{ SW_FALSE };
        /// @brief enableGPUNormalRebuild 를 참고하세요.
        uint8 _bGPUNormalRebuild{ SW_FALSE };
        /// @brief setVertexFormat 을 참고하세요.
        MeshVertexFormat _vertexFormat{ MeshVertexFormat::Packed };
        mutable mutex    _deformProgramMutex;
        /// @brief setGPUDeformProgram 을 참고하세요. 잠금(`_deformProgramMutex`) 안에서만 읽고 씁니다.
        shared_ptr<const vector<float4>> _deformProgram SW_GUARDED_BY( _deformProgramMutex );
        atomic<uint64>                                  _deformProgramGeneration{ 0 };
        /// @brief getRenderData 를 참고하세요. 생성자가 만들고 소멸까지 바뀌지 않는다(널 아님).
        unique_ptr<MeshRenderData> _renderData;
    };
} // namespace sw
