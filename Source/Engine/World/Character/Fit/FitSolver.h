/**
 * @file FitSolver.h
 * @brief 장비 피팅 관리자입니다. 잘라 내기, 조임, 밀어내기, 보고를 한 곳에서 실행합니다(`FitSolver`). 결과는 부품마다 삼각형 보임 마스크, 바인드 공간 정점 델타, 보고입니다.
 * @details 외형을 조립할 때(장비가 바뀔 때 한 번, 체형 모프를 적용한 바인드 포즈에서) 호출한다. 순서는 다음과 같다.
 *          1. 겹마다 표면 BVH 를 한 번 만들고 연산들이 나눠 쓴다(`FitSolveState::_listLayerSurface`).
 *          2. 변형 단계(`FitPhase::Deform`)에서는 안쪽, 바깥 쌍마다 상호작용 테이블의 변형 연산(조임, 밀어내기)이 정점 변위를 쌓고, 몇 번의 야코비 반복으로
 *             평균 변위를 적용한다. 움직인 겹의 BVH 는 다시 만든다.
 *          3. 손 보정 조각을 적용한다(체형 모프 가중치만큼).
 *          4. 덮임 단계(`FitPhase::Coverage`)에서는 변형 뒤의 위치로 덮인 삼각형을 표시하고(잘라 내기), 덮이지 않은 삼각형과 정점을 나누는 삼각형은
 *             남겨 경계 한 겹을 막는다. 부품이 적은 숨김 영역은 경계 없이 뺀다.
 *          5. 검증 단계(`FitPhase::Validate`)에서는 단단한 부품끼리의 관통 목록을 만든다(자동으로 풀지 않는다).
 *          변위는 굽기(`CharacterMeshUtil::createBakedMesh`)가 사본의 레스트 정점에 더하고, 잘린 삼각형도 굽기가 인덱스에서 뺀다. 그래서 오버드로와 Z 파이팅이 없다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Character/Fit/BodyShapeSet.h"
#include "Engine/World/Character/Fit/IFitOperator.h"
#include "Engine/World/Character/Fit/SurfaceBVH.h"

namespace sw
{
    struct AppearanceGeometry;
    struct CharacterBoneArray;
    struct FitProfileDef;

    class FitPartDef;
    class FitTables;

    /** @brief 피팅에 들어가는 부품 하나입니다(몸도 부품이며 겹은 `Body` 입니다). 형상은 체형을 적용한 바인드 공간입니다. */
    struct FitPartInput
    {
        hashed_string             _name{};
        const AppearanceGeometry* _pGeometry{ nullptr };
        const FitPartDef*         _pFitData{ nullptr };
    };
} // namespace sw

namespace sw
{
    /** @brief 피팅 입력입니다. 부품들, 바인드 본(고리, 영역, 감쇠 축), 체형 모프 가중치(체형별 보정 조각)를 담습니다. */
    struct FitInput
    {
        vector<FitPartInput>      _listPart{};
        vector<BodyMorphWeight>   _listMorphWeight{};
        const CharacterBoneArray* _pBindBones{ nullptr };
    };
} // namespace sw

namespace sw
{
    /** @brief 부품 하나의 피팅 결과입니다. */
    struct SW_API FitPartResult
    {
        hashed_string  _name{};
        vector<uint32> _listVisibleBit{};   ///< 삼각형마다 한 비트다(1 = 보임). 32 개씩 한 워드에 담는다.
        vector<float3> _listVertexDelta{};  ///< 바인드 공간 정점 델타다(입력 형상의 정점 수).
        vector<uint16> _listVertexRegion{}; ///< 정점마다 몸 영역 번호(`FitTables::assignRegions`, 풀이가 구한 것). 바인드 본 없이 풀었으면 모두 `kNoGroup` 이고, 풀이 없이 만든 결과는 비어 있다.
        uint32         _triangleCount{ 0 };
        uint32         _cutTriangleCount{ 0 };

        /** @brief 모든 삼각형이 보이고 델타가 0 인 결과로 초기화합니다(피팅 없이 절단과 찢김만 쓸 때 씁니다). */
        void initialize( uint32 triangleCount, uint32 vertexCount );
        /** @brief 삼각형이 보이면 true 입니다. */
        bool isTriangleVisible( uint32 triangle ) const;
        /** @brief 삼각형의 보임 비트를 바꿉니다(절단과 찢김이 같은 마스크에 씁니다). */
        void setTriangleVisible( uint32 triangle, bool bVisible );
        /** @brief 마스크가 0 이 아닌 삼각형을 숨깁니다(절단, 다 찢긴 삼각형. 잘라 내기와 같은 경로입니다). 숨긴 수를 반환합니다. */
        uint32 hideTriangles( vector_reference<const uint8> listTriangleHidden );
    };
} // namespace sw

namespace sw
{
    /** @brief 단단함끼리의 관통 하나입니다(부품 번호는 입력 순서). */
    struct FitPenetration
    {
        uint32  _partA{ 0 };
        uint32  _partB{ 0 };
        uint32  _vertexCount{ 0 };
        float32 _maxDepth{ 0.0f };
        /** @brief 파고든 정점의 바인드 공간 위치입니다(앞의 `kMaxPointCount` 개만). 편집 창이 뷰포트에 점으로 찍습니다. `_vertexCount` 는 전부 센 수입니다. */
        vector<float3> _listPoint{};

        static constexpr uint32 kMaxPointCount = 512;
    };
} // namespace sw

namespace sw
{
    /** @brief 피팅 보고입니다. 관통 목록과 설명 문장을 담으며, 편집 창에 표시됩니다. */
    struct FitReport
    {
        vector<FitPenetration> _listPenetration{};
        vector<string>         _listMessage{};
        vector<const utf8*>    _listMessageID{}; ///< `_listMessage` 와 같은 순서의 종류 id(글자 상수). `addMessage` 로만 더한다.

        /** @brief 설명 문장 하나를 종류 id(`"영역.사건"` 글자 상수)와 함께 더합니다. 테스트는 문장이 아니라 id 로 찾는다. */
        void addMessage( const utf8* pID, string text )
        {
            _listMessage.push_back( std::move( text ) );
            _listMessageID.push_back( pID );
        }

        /** @brief 종류 id 가 @p pID 인 문장의 수입니다. */
        uint32 countWithID( const utf8* pID ) const
        {
            uint32 count = 0;
            for ( const utf8* pMessageID : _listMessageID )
            {
                if ( string_view( pMessageID ) == string_view( pID ) )
                    ++count;
            }
            return count;
        }
    };
} // namespace sw

namespace sw
{
    /** @brief 피팅 결과 전부입니다. 부품 순서는 입력 순서입니다. */
    struct FitResult
    {
        vector<FitPartResult> _listPart{};
        FitReport             _report{};
    };
} // namespace sw

namespace sw
{
    /** @brief 풀이 중인 부품 하나의 상태입니다(연산이 읽고 씁니다). */
    struct FitPartState
    {
        vector<float3>       _listBindPosition{}; ///< 입력 위치(변하지 않음)
        vector<float3>       _listPosition{};     ///< 현재 위치다.
        vector<float3>       _listNormal{};       ///< 입력 법선(변위 방향)
        vector<float3>       _listDisplacement{}; ///< 이번 반복에 쌓인 변위다.
        vector<uint32>       _listDisplacementCount{};
        vector<uint16>       _listVertexRegion{}; ///< 정점마다 몸 영역 번호(`FitTables` 순서)
        vector<uint8>        _listCovered{};      ///< 삼각형마다 덮임 표시(덮임 단계)
        vector<uint8>        _listHidden{};       ///< 삼각형마다 숨김 영역 표시를 가진다.
        vector<float3>       _listFalloffAxis{};  ///< 정점마다 감쇠 축(주 본에서 첫 자식으로 가는 방향)을 가진다. 없으면 0 이다.
        const FitPartInput*  _pInput{ nullptr };
        const FitProfileDef* _pProfile{ nullptr };
        int32                _layerOrder{ 0 };
        uint32               _layerIndex{ 0 };
        uint32               _surfaceIndex{ 0 }; ///< 겹 표면 안의 표면 번호다.
        uint8                _bMoved{ SW_FALSE };
    };
} // namespace sw

namespace sw
{
    /** @brief 풀이 상태입니다. 연산(`IFitOperator`)이 받는 값이며, 사용자 연산도 이것만 봅니다. */
    struct SW_API FitSolveState
    {
        vector<FitPartState>      _listPart{};
        vector<SurfaceBVH>        _listLayerSurface{}; ///< 겹마다 표면 BVH(삼각형의 `_part` 는 부품 번호)
        FitReport*                _pReport{ nullptr };
        const FitTables*          _pTables{ nullptr };
        const CharacterBoneArray* _pBindBones{ nullptr };

        /** @brief 정점 변위를 쌓습니다(반복 끝에 평균). */
        void addDisplacement( uint32 part, uint32 vertex, const float3& displacement );
        /** @brief 부품의 겹 표면입니다. */
        const SurfaceBVH& getLayerSurface( uint32 part ) const { return _listLayerSurface[_listPart[part]._layerIndex]; }
    };
} // namespace sw

namespace sw
{
    /** @brief 피팅 관리자입니다. 연산 레지스트리를 가지고(기본 연산 넷이 등록되어 있습니다), 테이블과 입력을 받아 결과를 냅니다. */
    class SW_API FitSolver
    {
    public:
        FitSolver();

        /** @brief 연산 레지스트리입니다. 테이블을 읽기 전에 사용자 연산을 등록합니다. */
        FitOperatorRegistry& getOperatorRegistry() { return _operatorRegistry; }
        /** @brief 연산 레지스트리입니다(읽기). */
        const FitOperatorRegistry& getOperatorRegistry() const { return _operatorRegistry; }
        /** @brief 변형 단계의 야코비 반복 수입니다(기본 3). */
        void setIterationCount( uint32 iterationCount ) { _iterationCount = iterationCount == 0 ? 1 : iterationCount; }

        /**
         * @brief 피팅을 풉니다.
         * @return 입력이 틀리면(형상 없음, 모르는 겹, 프로필, 테이블에 없는 연산) 보고에 문장을 남기고 false 를 반환합니다.
         */
        bool solve( const FitTables& tables, const FitInput& input, FitResult& outResult ) const;

    private:
        [[nodiscard]] bool prepareState( const FitTables& tables, const FitInput& input, FitSolveState& outState, FitReport& outReport ) const;
        void               runPhase( FitPhase phase, const FitTables& tables, FitSolveState& state ) const;

    private:
        FitOperatorRegistry _operatorRegistry;
        uint32              _iterationCount;
    };
} // namespace sw
