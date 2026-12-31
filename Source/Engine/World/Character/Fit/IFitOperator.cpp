#include "pch.h"

#include "Engine/World/Character/Fit/IFitOperator.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Math/MathUtil.h"
#include "Core/Registry/RegistrationList.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/World/Character/Fit/AppearanceGeometry.h"
#include "Engine/World/Character/Fit/FitPartDef.h"
#include "Engine/World/Character/Fit/FitSolver.h"
#include "Engine/World/Character/Fit/FitTables.h"

namespace sw
{
    namespace
    {
        struct IFitOperatorInternal
        {
            static constexpr float32 kMinCorrectionSquared  = 1.0e-14f;
            static constexpr float32 kDefaultMargin         = 0.002f;
            static constexpr float32 kDefaultSearchDistance = 0.05f;
            static constexpr float32 kRayStartOffset        = 1.0e-4f;

            template <size_t Count>
            static bool containsName( const hashed_string& name, const utf8* const ( &arrName )[Count] )
            {
                return ContainerUtil::containsIf( arrName, [&name]( const utf8* pName )
                { return name == hashed_string( pName ); } );
            }

            static constexpr float32 kDefaultPushStrength = 1.0f; ///< 상호작용이 `strength` 를 적지 않은 밀어내기의 세기

            /**
             * @brief 상호작용 인자 @p pName 이 있으면 그 값, 없으면 @p profileValue 입니다.
             * @details 인자는 프로필 값(또는 이 연산자의 이름 있는 기본값)을 덮는 선택 칸이다 — 대신할 값은 늘 데이터 · 이름 있는 상수에서 온다.
             */
            static float32 findArgumentOr( const IFitOperator::PairContext& pair, const utf8* pName, float32 profileValue )
            {
                const optional<float32> argument = pair._pInteraction != nullptr ? pair._pInteraction->findArgument( hashed_string( pName ) ) : nullopt;
                return argument.has_value() ? *argument : profileValue;
            }

            /** @brief 한 축의 좌표로 정렬한 제약 정점 하나입니다. */
            struct SortedPoint
            {
                float32 _key;
                uint32  _vertex;
            };

            static float32 getAxisValue( const float3& position, uint32 axis ) { return axis == 0u ? position._x : ( axis == 1u ? position._y : position._z ); }

            /**
             * @brief 제약된 정점(양 > 0)의 양을 이웃으로 감쇠시켜 퍼뜨립니다. 가장 가까운 제약 정점의 양 × 감쇠(본 축을 따른 거리 / 폭)를 씁니다.
             * @details 축이 없는 정점(스킨 없음)은 그냥 거리로 측정한다. 부드럽게 오므라들거나 부풀게 하는 것이 목적이다.
             */
            static void spreadWithFalloff( const FitSolveState::PartState& part, float32 falloffWidth, vector<float32>& inoutListAmount )
            {
                if ( falloffWidth <= 0.0f )
                    return;
                vector<uint32> listConstrained;
                for ( uint32 vertex = 0; vertex < inoutListAmount.size(); ++vertex )
                {
                    if ( inoutListAmount[vertex] > 0.0f )
                        listConstrained.push_back( vertex );
                }
                if ( listConstrained.empty() )
                    return;
                const vector<float32> listSource = inoutListAmount;
                // 제약 정점을 가장 긴 축의 좌표로 정렬해 두면, 그 축 차이만으로 지금까지의 최선보다 먼 곳에서 훑기를 멈춘다(정점 × 제약 전수 대신).
                // 가중치가 본 축 방향 거리라 반지름으로 자를 수 없어 공간 해시가 아니라 한계 없는 정확한 최근접을 찾는다. 동률은 번호가 작은 정점이다.
                float3 boundsMin = part._listBindPosition[listConstrained.front()];
                float3 boundsMax = boundsMin;
                for ( const uint32 constrained : listConstrained )
                {
                    boundsMin = float3::min( boundsMin, part._listBindPosition[constrained] );
                    boundsMax = float3::max( boundsMax, part._listBindPosition[constrained] );
                }
                const float3        extent    = boundsMax - boundsMin;
                const bool          bLongestX = extent._x >= extent._y && extent._x >= extent._z;
                const uint32        sortAxis  = bLongestX ? 0u : ( extent._y >= extent._z ? 1u : 2u );
                vector<SortedPoint> listSorted;
                listSorted.reserve( listConstrained.size() );
                for ( const uint32 constrained : listConstrained )
                {
                    listSorted.push_back( SortedPoint{ getAxisValue( part._listBindPosition[constrained], sortAxis ), constrained } );
                }
                VectorUtil::sort( listSorted, []( const SortedPoint& lhs, const SortedPoint& rhs )
                { return lhs._key < rhs._key; } );
                // 정점끼리 독립이라 구간으로 나눠 돌린다. 본문은 부품 · 원본 사본 · 정렬 목록을 읽기만 하고 제 구간의 칸에만 쓴다.
                EngineThreadAccess::parallelFor(
                    static_cast<uint32>( inoutListAmount.size() ), ParallelSchedule::byCost(),
                    [&part, &listSource, &listSorted, sortAxis, falloffWidth]( uint32 start, uint32 end, span<float32> outListAmount )
                {
                    for ( uint32 vertex = start; vertex < end; ++vertex )
                    {
                        if ( listSource[vertex] > 0.0f )
                            continue;
                        const float3& position        = part._listBindPosition[vertex];
                        const float32 key             = getAxisValue( position, sortAxis );
                        uint32        nearest         = listSorted.front()._vertex;
                        float32       nearestDistance = MathUtil::kMaxFloat;
                        const auto    offer           = [&]( const SortedPoint& point )
                        {
                            // 축 차이가 최선보다 크면 이 방향의 나머지는 모두 더 멀다(false 를 돌려 멈춘다)
                            const float32 axisDelta = point._key - key;
                            if ( axisDelta * axisDelta > nearestDistance )
                                return false;
                            const float32 distanceSquared = float3::getDistanceSquared( position, part._listBindPosition[point._vertex] );
                            const bool    bTieWins        = distanceSquared == nearestDistance && point._vertex < nearest;
                            if ( distanceSquared < nearestDistance || bTieWins )
                            {
                                nearestDistance = distanceSquared;
                                nearest         = point._vertex;
                            }
                            return true;
                        };
                        const size_t split = static_cast<size_t>( std::lower_bound( listSorted.begin(), listSorted.end(), key, []( const SortedPoint& point, float32 value )
                        { return point._key < value; } ) - listSorted.begin() );
                        for ( size_t upper = split; upper < listSorted.size(); ++upper )
                        {
                            if ( offer( listSorted[upper] ) == false )
                                break;
                        }
                        for ( size_t lower = split; lower > 0; --lower )
                        {
                            if ( offer( listSorted[lower - 1] ) == false )
                                break;
                        }
                        const float3& axis            = part._listFalloffAxis[vertex];
                        const float3  offset          = position - part._listBindPosition[nearest];
                        const float32 axialSpan       = axis == float3::Zero ? offset.getLength() : MathUtil::abs( offset.dot( axis ) );
                        const float32 weight          = CharacterGeometryUtil::computeFalloff( axialSpan / falloffWidth );
                        outListAmount[vertex - start] = listSource[nearest] * weight;
                    }
                },
                    span<float32>( inoutListAmount ) );
            }

            /** @brief 이름 → 연산 목록입니다. 등록(모듈 로더 스레드)과 찾기(표를 읽는 워커)가 겹쳐 잠금을 든 목록이다. */
            static SW_DEFINE_REGISTRY( getOperators, LockedRegistrationList<const IFitOperator>, RegistrationOrder::Insertion, TextCase::IgnoreCase )
        };

        /** @brief 조임입니다. 단단한 바깥 겹의 안면(또는 손으로 적은 고리) 밖에 있는 부드러운 안쪽 정점을 안으로 당깁니다. 본 축을 따라 감쇠합니다. */
        class FitShrinkOperator final : public IFitOperator
        {
        public:
            string_view getName() const override { return "Shrink"; }
            FitPhase    getPhase() const override { return FitPhase::Deform; }
            bool        canAcceptArgument( const hashed_string& name ) const override
            {
                static constexpr const utf8* kArrArgument[] = { "strength", "margin", "searchDistance", "falloffWidth" };
                return IFitOperatorInternal::containsName( name, kArrArgument );
            }

            void collectAskedParts( const FitSolveState& state, const IFitOperator::PairContext& pair, vector<uint32>& inoutListPart ) const override
            {
                const bool bSoft = state._listPart[pair._innerPart]._pProfile->_rigidity < 1.0f;
                if ( bSoft && state._listPart[pair._outerPart]._pInput->_pFitData->getRings().empty() )
                    inoutListPart.push_back( pair._outerPart );
            }

            void execute( FitSolveState& state, const IFitOperator::PairContext& pair ) const override
            {
                const FitSolveState::PartState& inner    = state._listPart[pair._innerPart];
                const FitSolveState::PartState& outer    = state._listPart[pair._outerPart];
                const float32                   softness = 1.0f - inner._pProfile->_rigidity;
                if ( softness <= 0.0f )
                    return;
                const float32             strength     = IFitOperatorInternal::findArgumentOr( pair, "strength", inner._pProfile->_shrinkStrength ) * softness;
                const float32             margin       = IFitOperatorInternal::findArgumentOr( pair, "margin", IFitOperatorInternal::kDefaultMargin );
                const float32             search       = IFitOperatorInternal::findArgumentOr( pair, "searchDistance", IFitOperatorInternal::kDefaultSearchDistance );
                const float32             falloffWidth = IFitOperatorInternal::findArgumentOr( pair, "falloffWidth", inner._pProfile->_falloffWidth );
                const vector<FitRingDef>& listRing     = outer._pInput->_pFitData->getRings();
                if ( listRing.empty() == false )
                {
                    for ( const FitRingDef& ring : listRing )
                    {
                        applyRing( state, pair._innerPart, ring, strength, margin, search, falloffWidth );
                    }
                    return;
                }
                applySurface( state, pair, strength, margin, search, falloffWidth );
            }

        private:
            static void applyRing( FitSolveState& state, uint32 innerIndex, const FitRingDef& ring, float32 strength, float32 margin, float32 search, float32 falloffWidth )
            {
                const FitSolveState::PartState& inner      = state._listPart[innerIndex];
                float4x4                        boneMatrix = float4x4::Identity;
                if ( ring._bone.empty() == false && state._pBindBones != nullptr )
                {
                    const optional<uint32> boneIndex = state._pBindBones->findBone( ring._bone );
                    if ( boneIndex.has_value() )
                        boneMatrix = state._pBindBones->_listModel[*boneIndex];
                }
                const float3  center       = float3::transform( ring._offset, boneMatrix );
                const float3  axis         = CharacterGeometryUtil::makeUnitOr( float3::transformVector( ring._axis, boneMatrix ), float3::UnitY );
                const float32 targetRadius = MathUtil::max( 0.0f, ring._radius - margin );
                const float32 halfWidth    = ring._width * 0.5f;
                for ( uint32 vertex = 0; vertex < inner._listBindPosition.size(); ++vertex )
                {
                    // 바인드 위치에서 목표를 정하고 현재 위치와의 차를 낸다. 야코비 반복이 몇 번이든 같은 곳에 멈춘다.
                    const float3& bindPosition = inner._listBindPosition[vertex];
                    const float3  relative     = bindPosition - center;
                    const float32 axial        = relative.dot( axis );
                    const float3  radial       = relative - axis * axial;
                    const float32 radius       = radial.getLength();
                    if ( radius <= targetRadius || radius > ring._radius + search )
                        continue;
                    const float32 axialOutside = MathUtil::max( 0.0f, MathUtil::abs( axial ) - halfWidth );
                    const float32 weight       = falloffWidth > 0.0f ? CharacterGeometryUtil::computeFalloff( axialOutside / falloffWidth ) : ( axialOutside > 0.0f ? 0.0f : 1.0f );
                    if ( weight <= 0.0f )
                        continue;
                    const float32 newRadius  = MathUtil::lerp( radius, targetRadius, MathUtil::saturate( weight * strength ) );
                    const float3  desired    = bindPosition + radial * ( ( newRadius - radius ) / radius );
                    const float3  correction = desired - inner._listPosition[vertex];
                    if ( correction.getLengthSquared() > IFitOperatorInternal::kMinCorrectionSquared )
                        state.addDisplacement( innerIndex, vertex, correction );
                }
            }

            static void applySurface( FitSolveState& state, const IFitOperator::PairContext& pair, float32 strength, float32 margin, float32 search, float32 falloffWidth )
            {
                const FitSolveState::PartState& inner       = state._listPart[pair._innerPart];
                const SurfaceBVH&               surface     = state.updateLayerSurface( pair._outerPart );
                const uint16                    outerFilter = static_cast<uint16>( pair._outerPart );
                vector<float32>                 listAmount( inner._listPosition.size(), 0.0f );
                // 정점마다 광선 하나라 구간으로 나눠 돌린다. 본문은 안쪽 부품 · 표면 BVH 를 읽기만 하고, 제 구간의 칸과 구간마다 만든 후보 · 교차 스크래치에만 쓴다.
                EngineThreadAccess::parallelFor(
                    static_cast<uint32>( listAmount.size() ), ParallelSchedule::byCost(),
                    [&inner, &surface, outerFilter, search, margin]( uint32 start, uint32 end, span<float32> outListAmount )
                {
                    vector<SlotHandle>         listScratch;
                    vector<SurfaceBVH::RayHit> listHit;
                    for ( uint32 vertex = start; vertex < end; ++vertex )
                    {
                        // 안쪽(법선 반대)으로 쏴서 바깥 부품을 지나는 가장 깊은 면이 바깥 겹의 안면이다. 그보다 안으로 당긴다.
                        const float3 inward = -inner._listNormal[vertex];
                        surface.collectHits( inner._listPosition[vertex], inward, search, listScratch, listHit, outerFilter );
                        if ( listHit.empty() == false )
                            outListAmount[vertex - start] = listHit.back()._distance + margin;
                    }
                },
                    span<float32>( listAmount ) );
                IFitOperatorInternal::spreadWithFalloff( inner, falloffWidth, listAmount );
                for ( uint32 vertex = 0; vertex < listAmount.size(); ++vertex )
                {
                    if ( listAmount[vertex] > 0.0f )
                        state.addDisplacement( pair._innerPart, vertex, -inner._listNormal[vertex] * ( listAmount[vertex] * strength ) );
                }
            }
        };

        /** @brief 밀어내기입니다. 단단한 안쪽 겹 위의 부드러운 바깥 겹(갑옷 위 망토)을 바깥으로 밉니다. */
        class FitPushOperator final : public IFitOperator
        {
        public:
            string_view getName() const override { return "Push"; }
            FitPhase    getPhase() const override { return FitPhase::Deform; }
            bool        canAcceptArgument( const hashed_string& name ) const override
            {
                static constexpr const utf8* kArrArgument[] = { "strength", "distance", "searchDistance", "falloffWidth" };
                return IFitOperatorInternal::containsName( name, kArrArgument );
            }

            void collectAskedParts( const FitSolveState& state, const IFitOperator::PairContext& pair, vector<uint32>& inoutListPart ) const override
            {
                if ( state._listPart[pair._outerPart]._pProfile->_rigidity < 1.0f )
                    inoutListPart.push_back( pair._innerPart );
            }

            void execute( FitSolveState& state, const IFitOperator::PairContext& pair ) const override
            {
                const FitSolveState::PartState& outer    = state._listPart[pair._outerPart];
                const float32                   softness = 1.0f - outer._pProfile->_rigidity;
                if ( softness <= 0.0f )
                    return;
                const float32     strength     = IFitOperatorInternal::findArgumentOr( pair, "strength", IFitOperatorInternal::kDefaultPushStrength ) * softness;
                const float32     distance     = IFitOperatorInternal::findArgumentOr( pair, "distance", outer._pProfile->_pushDistance );
                const float32     search       = IFitOperatorInternal::findArgumentOr( pair, "searchDistance", IFitOperatorInternal::kDefaultSearchDistance );
                const float32     falloffWidth = IFitOperatorInternal::findArgumentOr( pair, "falloffWidth", outer._pProfile->_falloffWidth );
                const SurfaceBVH& surface      = state.updateLayerSurface( pair._innerPart );
                const uint16      innerFilter  = static_cast<uint16>( pair._innerPart );
                vector<float32>   listAmount( outer._listPosition.size(), 0.0f );
                // 정점마다 광선 둘이라 구간으로 나눠 돌린다. 본문은 바깥 부품 · 표면 BVH 를 읽기만 하고, 제 구간의 칸과 구간마다 만든 후보 스크래치에만 쓴다.
                EngineThreadAccess::parallelFor(
                    static_cast<uint32>( listAmount.size() ), ParallelSchedule::byCost(),
                    [&outer, &surface, innerFilter, search, distance]( uint32 start, uint32 end, span<float32> outListAmount )
                {
                    vector<SlotHandle> listScratch;
                    for ( uint32 vertex = start; vertex < end; ++vertex )
                    {
                        const float3& position = outer._listPosition[vertex];
                        const float3& normal   = outer._listNormal[vertex];
                        // 바깥으로 쏴서 안쪽 부품의 뒷면에 맞으면 그 안에 묻힌 것이다.
                        const optional<SurfaceBVH::RayHit> insideHit = surface.findNearestHit( position, normal, search, listScratch, innerFilter );
                        if ( insideHit.has_value() && insideHit->_bFrontFace == SW_FALSE )
                        {
                            outListAmount[vertex - start] = insideHit->_distance + distance;
                            continue;
                        }
                        // 밖에 있어도 거리보다 가까우면 그만큼 띄운다.
                        const optional<SurfaceBVH::RayHit> outsideHit = surface.findNearestHit( position, -normal, distance, listScratch, innerFilter );
                        if ( outsideHit.has_value() && outsideHit->_bFrontFace == SW_TRUE )
                            outListAmount[vertex - start] = distance - outsideHit->_distance;
                    }
                },
                    span<float32>( listAmount ) );
                IFitOperatorInternal::spreadWithFalloff( outer, falloffWidth, listAmount );
                for ( uint32 vertex = 0; vertex < listAmount.size(); ++vertex )
                {
                    if ( listAmount[vertex] > 0.0f )
                        state.addDisplacement( pair._outerPart, vertex, outer._listNormal[vertex] * ( listAmount[vertex] * strength ) );
                }
            }
        };

        /** @brief 잘라 내기입니다. 안쪽 정점에서 법선 방향으로 쏜 광선이 판정 거리 안에서 바깥 부품에 맞으면 덮임으로 보고, 세 정점이 덮이면 삼각형을 표시합니다. */
        class FitCutOperator final : public IFitOperator
        {
        public:
            string_view getName() const override { return "Cut"; }
            FitPhase    getPhase() const override { return FitPhase::Coverage; }
            bool        canAcceptArgument( const hashed_string& name ) const override
            {
                static constexpr const utf8* kArrArgument[] = { "distance" };
                return IFitOperatorInternal::containsName( name, kArrArgument );
            }

            void collectAskedParts( const FitSolveState& /*state*/, const IFitOperator::PairContext& pair, vector<uint32>& inoutListPart ) const override
            {
                inoutListPart.push_back( pair._outerPart );
            }

            void execute( FitSolveState& state, const IFitOperator::PairContext& pair ) const override
            {
                FitSolveState::PartState& inner    = state._listPart[pair._innerPart];
                const AppearanceGeometry& geometry = *inner._pInput->_pGeometry;
                // 이미 지울 삼각형(숨김 영역 · 앞서 건 바깥 부품이 덮은 것)은 다시 판정해도 그대로다 — 남은 삼각형이 쓰는 정점만 묻는다.
                vector<uint8> listVertexAsked( inner._listPosition.size(), SW_FALSE );
                bool          bAnyAsked = false;
                for ( uint32 triangle = 0; triangle < geometry.getTriangleCount(); ++triangle )
                {
                    if ( inner._listCovered[triangle] == SW_TRUE )
                        continue;
                    bAnyAsked = true;
                    for ( uint32 corner = 0; corner < 3; ++corner )
                    {
                        listVertexAsked[geometry.getCornerVertexIndex( triangle, corner )] = SW_TRUE;
                    }
                }
                if ( bAnyAsked == false )
                    return;
                const float32                   distance    = IFitOperatorInternal::findArgumentOr( pair, "distance", inner._pProfile->_coverageDistance );
                const SurfaceBVH&               surface     = state.updateLayerSurface( pair._outerPart );
                const uint16                    outerFilter = static_cast<uint16>( pair._outerPart );
                const FitSolveState::PartState& innerRead   = inner;
                vector<uint8>                   listVertexCovered( inner._listPosition.size(), SW_FALSE );
                // 정점마다 광선 하나라 구간으로 나눠 돌린다. 본문은 안쪽 부품 · 물을 정점 표시 · 표면 BVH 를 읽기만 하고, 제 구간의 칸과 구간마다 만든 후보 스크래치에만 쓴다.
                EngineThreadAccess::parallelFor(
                    static_cast<uint32>( listVertexCovered.size() ), ParallelSchedule::byCost(),
                    [&innerRead, &surface, &listVertexAsked = std::as_const( listVertexAsked ), distance, outerFilter]( uint32 start, uint32 end, span<uint8> outCovered )
                {
                    vector<SlotHandle> listScratch;
                    for ( uint32 vertex = start; vertex < end; ++vertex )
                    {
                        if ( listVertexAsked[vertex] == SW_FALSE )
                            continue;
                        const float3& normal = innerRead._listNormal[vertex];
                        const float3  origin = innerRead._listPosition[vertex] + normal * IFitOperatorInternal::kRayStartOffset;
                        if ( surface.findNearestHit( origin, normal, distance, listScratch, outerFilter ).has_value() )
                            outCovered[vertex - start] = SW_TRUE;
                    }
                },
                    span<uint8>( listVertexCovered ) );
                for ( uint32 triangle = 0; triangle < geometry.getTriangleCount(); ++triangle )
                {
                    const bool bCovered = listVertexCovered[geometry.getCornerVertexIndex( triangle, 0 )] == SW_TRUE && listVertexCovered[geometry.getCornerVertexIndex( triangle, 1 )] == SW_TRUE &&
                                          listVertexCovered[geometry.getCornerVertexIndex( triangle, 2 )] == SW_TRUE;
                    if ( bCovered )
                        inner._listCovered[triangle] = SW_TRUE;
                }
            }
        };

        /** @brief 보고입니다. 두 부품이 서로 파고든 정점을 셉니다(가장 가까운 면의 뒤에 있으면 안쪽입니다). 고치지 않습니다. */
        class FitReportOperator final : public IFitOperator
        {
        public:
            string_view getName() const override { return "Report"; }
            FitPhase    getPhase() const override { return FitPhase::Validate; }
            bool        canAcceptArgument( const hashed_string& name ) const override
            {
                static constexpr const utf8* kArrArgument[] = { "tolerance", "searchDistance" };
                return IFitOperatorInternal::containsName( name, kArrArgument );
            }

            void collectAskedParts( const FitSolveState& /*state*/, const IFitOperator::PairContext& pair, vector<uint32>& inoutListPart ) const override
            {
                inoutListPart.push_back( pair._innerPart );
                inoutListPart.push_back( pair._outerPart );
            }

            void execute( FitSolveState& state, const IFitOperator::PairContext& pair ) const override
            {
                const float32          tolerance = IFitOperatorInternal::findArgumentOr( pair, "tolerance", MathUtil::kCoarseEpsilon );
                const float32          search    = IFitOperatorInternal::findArgumentOr( pair, "searchDistance", IFitOperatorInternal::kDefaultSearchDistance );
                FitReport::Penetration penetration;
                penetration._partA = pair._innerPart;
                penetration._partB = pair._outerPart;
                countInside( state, pair._outerPart, pair._innerPart, tolerance, search, penetration );
                countInside( state, pair._innerPart, pair._outerPart, tolerance, search, penetration );
                if ( penetration._vertexCount == 0 || state._pReport == nullptr )
                    return;
                state._pReport->_listPenetration.push_back( penetration );
                StringBuilder<constant::buffer::kMax256> message;
                message.appendFormat( "parts '%#' and '%#' penetrate (rigid against rigid is not resolved automatically)", state._listPart[pair._innerPart]._pInput->_name.view(),
                                      state._listPart[pair._outerPart]._pInput->_name.view() );
                state._pReport->addMessage( "Character.FitRigidPenetration", message.toString() );
            }

        private:
            static void countInside( FitSolveState& state, uint32 testedPart, uint32 surfacePart, float32 tolerance, float32 search, FitReport::Penetration& inoutPenetration )
            {
                const FitSolveState::PartState& tested        = state._listPart[testedPart];
                const SurfaceBVH&               surface       = state.updateLayerSurface( surfacePart );
                const uint16                    surfaceFilter = static_cast<uint16>( surfacePart );
                // 정점마다 가장 가까운 점 하나라 거리는 구간으로 나눠 구하고(본문은 읽기만 하고 제 칸 · 제 스크래치에 쓴다), 세기 · 점 모으기는 정점 순서로 한다.
                vector<float32> listSignedDistance( tested._listPosition.size(), 0.0f );
                vector<uint8>   listFound( tested._listPosition.size(), SW_FALSE );
                EngineThreadAccess::parallelFor(
                    static_cast<uint32>( listSignedDistance.size() ), ParallelSchedule::byCost(),
                    [&tested, &surface, search, surfaceFilter]( uint32 start, uint32 end, span<float32> outListSignedDistance, span<uint8> outFound )
                {
                    vector<SlotHandle> listScratch;
                    for ( uint32 vertex = start; vertex < end; ++vertex )
                    {
                        const float3&                            position = tested._listPosition[vertex];
                        const optional<SurfaceBVH::ClosestPoint> closest  = surface.findClosestPoint( position, search, listScratch, surfaceFilter );
                        if ( closest.has_value() == false )
                            continue;
                        outListSignedDistance[vertex - start] = ( position - closest->_point ).dot( closest->_normal );
                        outFound[vertex - start]              = SW_TRUE;
                    }
                },
                    span<float32>( listSignedDistance ), span<uint8>( listFound ) );
                for ( uint32 vertex = 0; vertex < listSignedDistance.size(); ++vertex )
                {
                    const float3& position       = tested._listPosition[vertex];
                    const float32 signedDistance = listSignedDistance[vertex];
                    if ( listFound[vertex] == SW_FALSE || signedDistance >= -tolerance )
                        continue;
                    ++inoutPenetration._vertexCount;
                    inoutPenetration._maxDepth = MathUtil::max( inoutPenetration._maxDepth, -signedDistance );
                    if ( inoutPenetration._listPoint.size() < FitReport::Penetration::kMaxPointCount )
                        inoutPenetration._listPoint.push_back( position );
                }
            }
        };

        SW_STATIC_REGISTRATION( FitShrinkOperator, Shrink, );
        SW_STATIC_REGISTRATION( FitPushOperator, Push, );
        SW_STATIC_REGISTRATION( FitCutOperator, Cut, );
        SW_STATIC_REGISTRATION( FitReportOperator, Report, );
    } // namespace

    const IFitOperator* IFitOperator::find( const hashed_string& name )
    {
        return IFitOperatorInternal::getOperators().findByName( name.view() );
    }

    Subscription IFitOperator::subscribe( const IFitOperator* pOperator )
    {
        const string_view name = pOperator != nullptr ? pOperator->getName() : string_view{};
        return IFitOperatorInternal::getOperators().subscribe( pOperator, "Fit operator", name );
    }
} // namespace sw
