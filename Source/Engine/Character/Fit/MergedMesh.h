/**
 * @file MergedMesh.h
 * @brief 같은 애니메이션 단위(스켈레톤 하나)의 부품을 한 형상으로 병합합니다. 잘린 삼각형을 빼고 인덱스와 정점을 압축하며, 머티리얼(아틀라스) 그룹별 구간을 냅니다.
 * @details 스켈레톤을 넘어 병합하지 않는다. 부품마다 `_skeletonID` 가 같아야 하고, 다르면 실패한다(애니메이션 단위가 다르면 포즈 버퍼가
 *          다르다). 쉬고 있는 강체 부품(칼집에 꽂힌 검)은 쉬는 변환으로 옮겨 소켓 본에 가중치 1 로 묶어 같이 병합하고, 뽑을 때(`extractPart`)
 *          다시 분리한다. 머티리얼 그룹과 UV 아틀라스는 훅(`IMeshMergeHooks`)이 정한다. 아틀라스를 베이크하는 쪽이 UV 를 옮긴다.
 *          참고: 언리얼의 Leader Pose 와 Skeletal Mesh Merge, Mutable.
 */
#pragma once
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Foundation/Expected.h"
#include "Core/Foundation/Macros.h"
#include "Core/Foundation/TypeAliases.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Character/Fit/AppearanceGeometry.h"

namespace sw
{
    struct FitPartResult;

    /** @brief 병합에 들어가는 부품 하나입니다. */
    struct MeshMergeSource
    {
        hashed_string             _name{};
        hashed_string             _material{};
        const AppearanceGeometry* _pGeometry{ nullptr };
        const FitPartResult*      _pFit{ nullptr }; ///< 있으면 보임 마스크로 잘린 삼각형을 빼고 정점 델타를 더한다.
        float4x4                  _restTransform{}; ///< 강체 부품의 쉬는 위치다(유닛 공간). 스킨 부품은 항등이다.
        uint32                    _skeletonID{ 0 }; ///< 애니메이션 단위(스켈레톤) 번호다. 모두 같아야 병합한다.
        optional<uint32>          _socketBone;      ///< 있으면 강체 부품이며, 모든 정점을 이 본에 가중치 1 로 묶는다.
    };
} // namespace sw

namespace sw
{
    /** @brief 병합 결과의 머티리얼 그룹 구간입니다(그리기 호출 하나). */
    struct MergedSection
    {
        hashed_string _materialGroup{};
        uint32        _indexStart{ 0 };
        uint32        _indexCount{ 0 };
    };
} // namespace sw

namespace sw
{
    /** @brief 병합 결과에서 부품 하나가 차지한 정점 범위와, 분리할 때 필요한 정보입니다. */
    struct MergedPartRange
    {
        hashed_string    _name{};
        float4x4         _restTransform{};
        uint32           _vertexStart{ 0 };
        uint32           _vertexCount{ 0 };
        optional<uint32> _socketBone; ///< 강체 부품의 소켓 본(스킨 부품은 비어 있다)
    };
} // namespace sw

namespace sw
{
    class IMeshMergeHooks;

    /** @brief 병합 결과입니다. 형상의 `_listTrianglePart` 가 삼각형마다 부품 번호(`_listPart` 순서)입니다. */
    struct SW_API MergedMesh
    {
        AppearanceGeometry      _geometry{};
        vector<MergedSection>   _listSection{};
        vector<MergedPartRange> _listPart{};
        uint32                  _skeletonID{ 0 };

        // 부품 병합과 분리를 처리합니다(전부 static). */
        /**
         * @brief 부품들을 병합합니다. 보이는 삼각형만 남기고, 그것이 쓰는 정점만 남깁니다(압축). 모프는 이름으로 합칩니다(없는 부품은 0).
         * @return 스켈레톤이 섞였거나 형상이 없으면 그 까닭(대상은 부품 이름)입니다.
         */
        [[nodiscard]] static expected<void> merge( vector_reference<const MeshMergeSource> listSource, const IMeshMergeHooks* pHooks, MergedMesh& outMerged );
        /**
         * @brief 병합된 형상에서 부품 하나를 분리합니다(강체 부품을 뽑을 때). 강체 부품은 쉬는 변환의 역으로 부품 공간에 되돌려 놓습니다.
         * @return 이름의 부품이 없으면 false 를 반환합니다.
         */
        static bool extractPart( const MergedMesh& merged, const hashed_string& partName, AppearanceGeometry& outGeometry );
    };
} // namespace sw

namespace sw
{
    /** @brief 병합의 머티리얼 그룹과 아틀라스 훅입니다. 기본(널)이면 그룹 = 부품 머티리얼이고 UV 는 그대로입니다. */
    class SW_API IMeshMergeHooks
    {
    public:
        IMeshMergeHooks()                                    = default;
        virtual ~IMeshMergeHooks()                           = default;
        IMeshMergeHooks( const IMeshMergeHooks& )            = delete;
        IMeshMergeHooks& operator=( const IMeshMergeHooks& ) = delete;

        /** @brief 부품이 들어갈 머티리얼 그룹을 반환합니다(아틀라스 하나가 그룹 하나입니다). */
        virtual hashed_string getMaterialGroup( const MeshMergeSource& source ) const = 0;
        /** @brief 부품의 UV 를 그룹(아틀라스) 안의 위치로 옮깁니다. */
        virtual float2 remapUV( const MeshMergeSource& source, const float2& uv ) const = 0;
    };
} // namespace sw
