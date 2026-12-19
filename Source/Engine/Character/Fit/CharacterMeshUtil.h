/**
 * @file CharacterMeshUtil.h
 * @brief 메시 에셋(`Mesh`)과 외형 계산의 중립 형상(`AppearanceGeometry`) 사이의 다리입니다. 피팅은 형상에서 풀고, 결과는 베이크한 메시 사본으로 돌아갑니다.
 * @details 결정: 체형 모프와 피팅 델타는 사본의 레스트 정점에 베이크한다(GPU 모프 가중치로 매 프레임 걸지 않는다). 피팅은 그 체형을 적용한 형상에서 풀므로 체형이 바뀌면
 *          어차피 다시 풀어야 하고, 구우면 매 프레임 가중치를 내는 작업이 없어 같은 차림의 캐릭터가 군중 포즈를 나눌 수 있다(Mutable 이 결과 메시를 베이크하는 것과 같다).
 *          베이크한 모프 타깃은 사본에서 빠진다 — 커브 · 얼굴이 같은 이름에 가중치를 내도 두 번 걸리지 않는다. 베이크하지 않은 타깃(얼굴)은 그대로 남아 GPU 모프 풀이 건다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

namespace sw
{
    struct AppearanceGeometry;
    struct BodyMorphWeight;
    struct FitPartResult;
    struct MeshSkinVertex;
    struct SkinInfluence;

    class Mesh;

    /** @brief 병합 훅(`IMeshMergeHooks`)이 보는 조각 하나입니다. */
    struct MeshMergeSource
    {
        hashed_string _name{};
        hashed_string _material{};
    };
} // namespace sw

namespace sw
{
    /** @brief 병합의 머티리얼 그룹과 아틀라스 훅입니다. 훅이 없으면(nullptr) 그룹은 조각 이름이고 UV 는 그대로입니다. */
    class IMeshMergeHooks
    {
    public:
        IMeshMergeHooks()                                    = default;
        virtual ~IMeshMergeHooks()                           = default;
        IMeshMergeHooks( const IMeshMergeHooks& )            = delete;
        IMeshMergeHooks& operator=( const IMeshMergeHooks& ) = delete;

        /** @brief 조각이 들어갈 머티리얼 그룹을 반환합니다(아틀라스 하나가 그룹 하나입니다). */
        virtual hashed_string getMaterialGroup( const MeshMergeSource& source ) const = 0;
        /** @brief 조각의 UV 를 그룹(아틀라스) 안의 위치로 옮깁니다. */
        virtual float2 remapUV( const MeshMergeSource& source, const float2& uv ) const = 0;
    };
} // namespace sw

namespace sw
{
    /** @brief 구간이 있는 부품에서 병합에 넣을 구간 하나입니다 — 합친 메시에서 이 구간의 삼각형이 드는 조각입니다. */
    struct MeshMergeSectionPick
    {
        hashed_string _source{};   ///< 부품 메시의 구간 이름
        hashed_string _name{};     ///< 조각 이름(훅이 없을 때의 합친 구간 이름이자 훅에 넘기는 이름)
        hashed_string _material{}; ///< 조각의 머티리얼 경로(훅이 그룹을 고르는 재료)
    };

    /** @brief 메시 병합(`CharacterMeshUtil::mergeMeshes`)에 들어가는 부품 하나입니다. */
    struct MeshMergePart
    {
        hashed_string                _name{};     ///< 부품 이름(구간 없는 부품의 조각 이름 — 훅이 없을 때의 구간 이름이자 훅에 넘기는 이름)
        hashed_string                _material{}; ///< 구간 없는 부품의 머티리얼 경로(훅이 그룹을 고르는 재료)
        const Mesh*                  _pMesh{ nullptr };
        vector<MeshMergeSectionPick> _listSection{};   ///< 넣을 구간(조각마다 하나, 고르지 않은 구간의 삼각형은 빠진다). 비우면 메시 전체(LOD 0 — 구간을 가리지 않는다)가 조각 하나다
        optional<uint32>             _socketBone{};    ///< 있으면 스킨 없는 강체 부품(칼집에 꽂힌 검)이다. 정점을 `_restTransform` 으로 옮기고 모두 이 본(첫 부품의 뼈대 번호)에 가중치 1 로 묶는다
        float4x4                     _restTransform{}; ///< 강체 부품의 쉬는 자리(부품 공간 → 합친 메시의 바인드 공간, 회전 · 이동 · 균등 배율). `_socketBone` 이 없으면 읽지 않는다
    };
} // namespace sw

namespace sw
{
    /** @brief 합친 메시에서 조각 하나가 차지한 범위입니다. 조각은 정점도 인덱스도 이어진 범위 하나로 실리고, 인덱스는 그 정점 범위 안만 가리킵니다. */
    struct MeshMergeRange
    {
        uint32 _firstVertex{ 0 };
        uint32 _vertexCount{ 0 };
        uint32 _firstIndex{ 0 };
        uint32 _indexCount{ 0 };
    };

    /** @brief 합친 메시에서 부품 하나가 든 자리와, 다시 떼어 낼 때(`MeshMergeResult::extractPart`) 쓰는 값입니다. */
    struct MeshMergePartRange
    {
        hashed_string          _name{};
        optional<uint32>       _socketBone{};    ///< 강체 부품의 소켓 본(스킨 부품은 비어 있다)
        float4x4               _restTransform{}; ///< 강체 부품을 옮긴 변환(떼어 낼 때 역으로 되돌린다)
        vector<MeshMergeRange> _listRange{};     ///< 조각마다 하나(합친 순서)
    };
} // namespace sw

namespace sw
{
    /** @brief 메시 병합의 결과입니다. */
    struct SW_API MeshMergeResult
    {
        shared_ptr<Mesh>           _mesh{};
        vector<MeshMergePartRange> _listPart{}; ///< 입력 부품 순서

        /**
         * @brief 합친 메시에서 부품 하나를 새 메시로 떼어 냅니다(칼집의 검을 뽑을 때). 강체 부품은 쉬는 변환의 역으로 부품 공간에 되돌리고 스킨을 뗍니다.
         * @details 스킨 부품은 합친 메시의 스킨 · 역 바인드를 그대로 가집니다. 모프 타깃은 합친 메시의 이름을 모두 가지며 이 부품에 없던 타깃은 비어 있습니다.
         *          구간은 되살리지 않습니다(조각이 합친 그룹에 섞였다). 합친 메시는 바꾸지 않으므로 그 부품을 그만 그리려면 부르는 쪽이 구간을 숨기거나 다시 합칩니다.
         * @return 그 이름의 부품이 없거나 부품에 남은 삼각형이 없으면 그 까닭입니다.
         */
        [[nodiscard]] expected<shared_ptr<Mesh>> extractPart( const hashed_string& partName ) const;
    };
} // namespace sw

namespace sw
{
    /**
     * @struct CharacterMeshUtil
     * @brief 메시 ↔ 형상 변환입니다(전부 static).
     */
    struct SW_API CharacterMeshUtil
    {
        /**
         * @brief 메시의 삼각형을 위치로 이은 형상으로 만듭니다. 위치가 10 마이크로미터 안으로 같은 정점은 한 형상 정점이 됩니다(UV · 노멀 이음매를 넘어 잇는다).
         * @details 삼각형 i 는 메시의 삼각형 i 이고 `_listIndex[c]` 가 메시 모서리 c(인덱스 c 의 정점)의 형상 정점이다. 형상 정점은 메시 정점 순서로 처음 나온 위치마다 하나이고 노멀 · UV · 스킨은 그 정점 것이며, 모프 타깃은
         *          이름마다 형상 정점의 첫 정점 델타다. 피팅 연산이 이음매 양쪽을 같이 움직여 틈이 생기지 않는다. 결과는 결정적이라 보정 조각의 정점 번호가 이 형상을 가리킨다.
         */
        static void makeWeldedGeometry( const Mesh& mesh, AppearanceGeometry& outGeometry );
        /**
         * @brief `makeWeldedGeometry` 로 이은 형상에 체형 모프 가중치를 겁니다(`AppearanceGeometry::applyMorphs`). 피팅 입력이자 `createBakedMesh` 의 형상입니다.
         * @details 형상의 모프 타깃은 가중치가 0 이 아닌 이름만 편다 — 거는 데 쓰지 않는 타깃을 형상 정점 수만큼 펴지 않는다. 위치 · 노멀은 모든 타깃을 편 뒤 건 것과 같다.
         */
        static void makeMorphedWeldedGeometry( const Mesh& mesh, vector_reference<const BodyMorphWeight> listMorphWeight, AppearanceGeometry& outGeometry );
        /**
         * @brief 베이크한 메시 사본을 만듭니다 — 원본 정점에 모프 가중치를 더하고, 피팅 결과가 있으면 형상 정점의 델타를 더하고 보이지 않는 삼각형을 뺍니다.
         * @param listMorphWeight 구울 모프 가중치입니다. 메시에 없는 이름은 건너뛰고, 가중치가 0 이 아닌 타깃은 사본에서 뺍니다.
         * @param pWelded @p source 로 `makeWeldedGeometry` · `makeMorphedWeldedGeometry` 가 만든 형상입니다(번호 · 정점 수만 읽는다). 피팅 결과가 없으면 nullptr 입니다.
         * @param pFit 그 형상의 피팅 결과입니다(삼각형 보임 · 정점 델타, 바인드 공간). nullptr 이면 모프만 베이크합니다.
         * @return 형상 · 결과의 크기가 원본과 맞지 않거나 구간을 옮기지 못하면 오류를 남기고 nullptr 입니다. 남은 스킨 · 모프 · 구간은 남은 정점 번호로 옮깁니다.
         */
        static shared_ptr<Mesh> createBakedMesh( const Mesh& source, vector_reference<const BodyMorphWeight> listMorphWeight, const AppearanceGeometry* pWelded,
                                                 const FitPartResult* pFit );
        /**
         * @brief 같은 스켈레톤을 따르는 스킨드 부품들(또는 스킨 없는 부품들)을 구간이 있는 메시 하나로 합칩니다 — 유닛 하나가 몸과 옷을 한 번에 스키닝하고, 구간 컴포넌트가 자기 머티리얼로 그립니다.
         * @details 부품은 조각으로 편다 — 구간 없는 부품은 메시 전체가, 구간 있는 부품은 고른 구간(`MeshMergePart::_listSection`)마다 조각 하나다(언리얼 Skeletal Mesh Merge 가
         *          부품의 섹션마다 머티리얼 섹션을 내는 것과 같다). 합친 구간은 머티리얼 그룹마다 하나다. 그룹은 훅이 조각마다 고르고(`IMeshMergeHooks::getMaterialGroup` — 아틀라스
         *          하나가 그룹 하나, 훅이 없으면 조각 이름), 같은 그룹의 조각은 구간 안에서 입력 순서로 이어 붙는다. 구간의 시점 가시성은 원본 구간의 것이다.
         *          훅이 UV 를 옮기면(`remapUV`) 탄젠트를 다시 구한다. 훅은 조각의 이름 · 머티리얼만 본다(`MeshMergeSource`).
         *          조각이 쓰는 정점만 처음 쓰인 순서로 싣고 스킨 · 모프 타깃(이름으로 합치고 없는 부품은 0)이 따라온다. 낮은 상세 단계(LOD)는 합치지 않는다(병합 결과는 LOD 0 만 가진다).
         *          정점이 0 인 조각(덮인 삼각형을 모두 뺀 옷)은 빈 구간으로 남는다.
         *          덮인 삼각형 빼기와 피팅 델타는 병합 앞 단계인 `createBakedMesh` 가 한다. 병합에는 그 결과 메시를 넣는다.
         *          쉬고 있는 강체 부품(`MeshMergePart::_socketBone`)은 쉬는 자리로 옮겨 소켓 본 하나에 묶어 함께 스키닝하고, 뽑을 때 `MeshMergeResult::extractPart` 로 떼어 낸다.
         *          유닛의 그리기 호출에 얹혀 부품 오브젝트와 프레임마다의 소켓 갱신이 들지 않는다(언리얼 Mutable 도 소품을 본 하나에 묶어 합친다).
         * @return 부품이 없거나, 메시가 nullptr 이거나, 정점 애니메이션을 가졌거나, 고른 구간이 메시에 없거나, 훅 없이 조각 이름이 겹쳤거나, 한 그룹에 시점 가시성이 섞였거나, 스킨 유무 · 본 수가 섞였거나,
         *         강체 부품이 첫 부품이거나 제 스킨을 가졌거나 소켓 본이 첫 부품의 본 수 밖이거나, 합친 정점이 하나도 없으면 그 까닭입니다.
         */
        [[nodiscard]] static expected<MeshMergeResult> mergeMeshes( vector_reference<const MeshMergePart> listPart, const IMeshMergeHooks* pHooks );
        /** @brief 메시 정점의 본 영향을 형상의 스킨 가중치로 옮깁니다(슬롯 그대로). */
        [[nodiscard]] static SkinInfluence toSkinInfluence( const MeshSkinVertex& skin );
        /** @brief 형상의 스킨 가중치를 메시 정점의 본 영향으로 옮깁니다(슬롯 그대로). */
        [[nodiscard]] static MeshSkinVertex toMeshSkin( const SkinInfluence& influence );
    };
} // namespace sw

namespace sw
{
    template <typename TStage>
    class BakeStageKey; // Engine/Asset/BakeStageList.h

    /**
     * @struct BodySurfaceTransfer
     * @brief 몸 표면 옮기기 굽기 단계입니다(모델 임포트, 장비는 기본 체형에 한 번 만든다). 런타임 피팅 베이크(`CharacterMeshUtil::createBakedMesh`)와 달리 결과가 임포트 산출물이라 판을 가진다.
     */
    struct SW_API BodySurfaceTransfer
    {
        /** @brief 옮기기 결과를 바꾸는 수정마다 올리는 굽기 판입니다. 몸 메시 규칙(`body_surface`)이 있는 모델의 원본 해시에만 섞인다(`BakeStageList::mixVersions`). */
        static constexpr uint32 kBakeVersion = 0;

        /**
         * @brief 몸의 체형 모프와 스킨 가중치를 장비 메시로 옮깁니다. 장비 정점마다 몸의 가장 가까운 삼각형에 묶는다.
         * @details 옮긴 모프는 장비의 같은 이름 타깃을 바꾸고, 장비에만 있는 타깃은 남긴다. 스킨은 몸 스켈레톤(본 수)을 따른다. 묶이지 않은 정점(@p maxDistance 밖)은
         *          장비의 원래 스킨(없으면 첫 본)과 모프 0 이다. 그 수를 돌려주며, 0 이 아니면 부르는 쪽이 데이터 오류로 알린다(장비가 몸에서 너무 떨어졌다).
         * @param key 임포터의 굽기 단계 목록이 만든 키입니다(`BakeStageList::makeKey`). 판을 원본 해시에 섞는 목록 밖에서는 부를 수 없다.
         * @return 몸에 스킨이 없으면 오류를 남기고 장비를 바꾸지 않은 채 장비 정점 수를 돌려줍니다(아무것도 묶지 못했다).
         */
        static uint32 transfer( const BakeStageKey<BodySurfaceTransfer>& key, const Mesh& body, Mesh& inoutGarment, float32 maxDistance );
    };
} // namespace sw
