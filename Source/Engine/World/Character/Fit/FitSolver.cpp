#include "pch.h"

#include "Engine/World/Character/Fit/FitSolver.h"

#include "Core/Algorithm/VectorUtil.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/World/Character/Fit/AppearanceGeometry.h"
#include "Engine/World/Character/Fit/FitPartDef.h"
#include "Engine/World/Character/Fit/FitTables.h"

namespace sw
{
    namespace
    {
        struct FitSolverInternal
        {
            static constexpr float32 kMinDisplacementSquared = 1.0e-14f;
            static constexpr uint32  kBitsPerWord            = 32; ///< 보이는 삼각형 비트의 낱말 폭

            static constexpr uint32 kDefaultIterationCount = 3;

            /** @brief 쌍 (안쪽 @p inner, 바깥 @p outer)이 성립하는지 반환합니다. 순서가 작은 쪽이 안쪽이고, 같으면 입력에서 앞선 쪽이 안쪽입니다. */
            static bool isInnerOuterPair( const FitSolveState& state, uint32 inner, uint32 outer )
            {
                if ( inner == outer )
                    return false;
                const int32 innerOrder = state._parts[inner]._layerOrder;
                const int32 outerOrder = state._parts[outer]._layerOrder;
                return innerOrder < outerOrder || ( innerOrder == outerOrder && inner < outer );
            }

            /** @brief 정점마다 감쇠 축을 구합니다. 주 본에서 첫 자식(없으면 부모에서 그 본)으로 가는 방향입니다. 스킨이 없으면 0 입니다. */
            static void computeFalloffAxes( const AppearanceGeometry& geometry, const CharacterBoneArray* pBones, vector<float3>& outAxes )
            {
                outAxes.assign( geometry.getVertexCount(), float3::Zero );
                if ( pBones == nullptr || geometry.isSkinned() == false )
                    return;
                const uint32   boneCount = pBones->getBoneCount();
                vector<float3> boneAxes( boneCount, float3::Zero );
                for ( uint32 boneIndex = 0; boneIndex < boneCount; ++boneIndex )
                {
                    const float3 bonePosition = pBones->_models[boneIndex].getTranslation();
                    for ( uint32 childIndex = boneIndex + 1; childIndex < boneCount; ++childIndex )
                    {
                        if ( pBones->_parents[childIndex] != static_cast<int32>( boneIndex ) )
                            continue;
                        boneAxes[boneIndex] = CharacterGeometryUtil::makeUnitOr( pBones->_models[childIndex].getTranslation() - bonePosition, float3::Zero );
                        break;
                    }
                    const int32 parentIndex = pBones->_parents[boneIndex];
                    if ( boneAxes[boneIndex] == float3::Zero && parentIndex >= 0 )
                        boneAxes[boneIndex] = CharacterGeometryUtil::makeUnitOr( bonePosition - pBones->_models[static_cast<size_t>( parentIndex )].getTranslation(), float3::Zero );
                }
                for ( uint32 vertex = 0; vertex < geometry.getVertexCount(); ++vertex )
                {
                    const optional<uint32> joint = geometry._skins[vertex].findDominantJoint();
                    if ( joint.has_value() && *joint < boneCount )
                        outAxes[vertex] = boneAxes[*joint];
                }
            }

            static float32 findMorphWeight( const FitInput& input, const hashed_string& morph )
            {
                if ( morph.empty() )
                    return 1.0f;
                const BodyMorphWeight* pMorphWeight = VectorUtil::findBy<&BodyMorphWeight::_morph>( input._morphWeights, morph );
                return pMorphWeight != nullptr ? pMorphWeight->_weight : 0.0f;
            }

            static void rebuildMovedSurfaces( FitSolveState& state )
            {
                vector<uint8> layerDirtyList( state._layerSurfaces.size(), SW_FALSE );
                for ( FitPartState& part : state._parts )
                {
                    if ( part._bMoved == SW_FALSE )
                        continue;
                    state._layerSurfaces[part._layerIndex].setSurfacePositions( part._surfaceIndex, part._positionList );
                    layerDirtyList[part._layerIndex] = SW_TRUE;
                    part._bMoved                     = SW_FALSE;
                }
                for ( size_t layerIndex = 0; layerIndex < layerDirtyList.size(); ++layerIndex )
                {
                    if ( layerDirtyList[layerIndex] == SW_TRUE )
                        state._layerSurfaces[layerIndex].build();
                }
            }

            /** @brief 부품마다 변위 누적을 비웁니다(반복의 시작). */
            static void clearDisplacements( FitSolveState& state )
            {
                for ( FitPartState& part : state._parts )
                {
                    std::fill( part._displacements.begin(), part._displacements.end(), float3::Zero );
                    std::fill( part._displacementCounts.begin(), part._displacementCounts.end(), 0u );
                }
            }

            /** @brief 쌓은 변위를 정점마다 평균해 한 번에 적용합니다(야코비). 움직인 정점이 있으면 true 입니다. */
            [[nodiscard]] static bool applyDisplacements( FitSolveState& state )
            {
                bool bAnyMoved = false;
                for ( FitPartState& part : state._parts )
                {
                    for ( size_t vertex = 0; vertex < part._positionList.size(); ++vertex )
                    {
                        const uint32 count = part._displacementCounts[vertex];
                        if ( count == 0 )
                            continue;
                        const float3 displacement = part._displacements[vertex] * ( 1.0f / static_cast<float32>( count ) );
                        if ( displacement.getLengthSquared() <= kMinDisplacementSquared )
                            continue;
                        part._positionList[vertex] += displacement;
                        part._bMoved = SW_TRUE;
                        bAnyMoved    = true;
                    }
                }
                return bAnyMoved;
            }

            /** @brief 손 보정 조각을 체형 모프 가중치만큼 적용합니다. */
            static void applyCorrectives( const FitInput& input, FitSolveState& state )
            {
                for ( FitPartState& part : state._parts )
                {
                    for ( const FitCorrectiveDef& corrective : part._pInput->_pFitData->getCorrectives() )
                    {
                        const float32 weight = findMorphWeight( input, corrective._morph );
                        if ( weight == 0.0f )
                            continue;
                        for ( const FitCorrectiveDelta& delta : corrective._deltas )
                        {
                            if ( delta._vertex >= part._positionList.size() )
                                continue;
                            part._positionList[delta._vertex] += delta._offset * weight;
                            part._bMoved = SW_TRUE;
                        }
                    }
                }
            }

            /** @brief 숨김 영역을 가진 바깥 부품이 안쪽 부품의 삼각형 중 꼭짓점이 모두 그 영역에 있는 것을 숨김으로 적습니다. */
            static void markHiddenTriangles( const FitTables& tables, FitSolveState& state )
            {
                const uint32 partCount = static_cast<uint32>( state._parts.size() );
                for ( uint32 outer = 0; outer < partCount; ++outer )
                {
                    const vector<hashed_string>& hiddenRegions = state._parts[outer]._pInput->_pFitData->getHiddenRegions();
                    if ( hiddenRegions.empty() )
                        continue;
                    vector<uint16> hiddenIndices;
                    for ( const hashed_string& region : hiddenRegions )
                    {
                        // 표에 없는 영역은 부품 검증(`FitPartDef::validate`)이 이미 알렸다 — 숨길 것이 없다.
                        const optional<uint32> regionIndex = tables.findRegionIndex( region );
                        if ( regionIndex.has_value() )
                            hiddenIndices.push_back( static_cast<uint16>( *regionIndex ) );
                    }
                    for ( uint32 inner = 0; inner < partCount; ++inner )
                    {
                        if ( isInnerOuterPair( state, inner, outer ) == false )
                            continue;
                        FitPartState&             innerPart = state._parts[inner];
                        const AppearanceGeometry& geometry  = *innerPart._pInput->_pGeometry;
                        for ( uint32 triangle = 0; triangle < geometry.getTriangleCount(); ++triangle )
                        {
                            bool bAllHidden = true;
                            for ( uint32 corner = 0; corner < 3 && bAllHidden; ++corner )
                            {
                                const uint16 region = innerPart._vertexRegions[geometry.getCornerVertexIndex( triangle, corner )];
                                bAllHidden          = VectorUtil::contains( hiddenIndices, region );
                            }
                            if ( bAllHidden )
                                innerPart._hiddenList[triangle] = SW_TRUE;
                        }
                    }
                }
            }

            /**
             * @brief 부품 하나의 결과를 만듭니다(정점 영역 표는 결과로 옮긴다). 숨김 영역(작가의 마스크 — 덮임 거리 밖의 헐렁한 옷 밑도 지운다)이거나 덮인 삼각형을 지우되, 남는 삼각형과 정점을 나누면 남깁니다(경계 한 겹).
             * @details 언리얼 Mutable 의 마스크 · 메시 클립과 같은 자리다. 경계 한 겹은 옷 끝과 영역 경계가 정확히 맞지 않는 손목 · 목둘레의 틈을 막고, 피팅이 바깥 겹을 그 바깥으로 밀어 뚫고 나오지 않는다.
             */
            static void extractPartResult( FitPartState& part, FitPartResult& outResult )
            {
                const AppearanceGeometry& geometry = *part._pInput->_pGeometry;
                outResult._name                    = part._pInput->_name;
                outResult.initialize( geometry.getTriangleCount(), static_cast<uint32>( part._positionList.size() ) );
                outResult._vertexRegions = std::move( part._vertexRegions ); // 상태는 결과를 낸 뒤 버린다 — 굽기 쪽 숨김 영역이 다시 구하지 않는다
                for ( size_t vertex = 0; vertex < part._positionList.size(); ++vertex )
                {
                    outResult._vertexDeltas[vertex] = part._positionList[vertex] - part._bindPositions[vertex];
                }
                vector<uint8> touchesKeptList( geometry.getVertexCount(), SW_FALSE );
                for ( uint32 triangle = 0; triangle < outResult._triangleCount; ++triangle )
                {
                    if ( part._coveredList[triangle] == SW_TRUE || part._hiddenList[triangle] == SW_TRUE )
                        continue;
                    for ( uint32 corner = 0; corner < 3; ++corner )
                    {
                        touchesKeptList[geometry.getCornerVertexIndex( triangle, corner )] = SW_TRUE;
                    }
                }
                for ( uint32 triangle = 0; triangle < outResult._triangleCount; ++triangle )
                {
                    bool bCut = part._hiddenList[triangle] == SW_TRUE || part._coveredList[triangle] == SW_TRUE;
                    for ( uint32 corner = 0; corner < 3 && bCut; ++corner )
                    {
                        bCut = touchesKeptList[geometry.getCornerVertexIndex( triangle, corner )] == SW_FALSE;
                    }
                    if ( bCut )
                    {
                        outResult.setTriangleVisible( triangle, false );
                        ++outResult._cutTriangleCount;
                    }
                }
            }
        };
    } // namespace

    void FitPartResult::initialize( uint32 triangleCount, uint32 vertexCount )
    {
        _triangleCount    = triangleCount;
        _cutTriangleCount = 0;
        _visibleBits.assign( ( triangleCount + FitSolverInternal::kBitsPerWord - 1 ) / FitSolverInternal::kBitsPerWord, 0xFFFFFFFFu );
        const uint32 tailBits = triangleCount % FitSolverInternal::kBitsPerWord;
        if ( tailBits != 0 )
            _visibleBits.back() &= ( 1u << tailBits ) - 1u;
        _vertexDeltas.assign( vertexCount, float3::Zero );
    }

    bool FitPartResult::isTriangleVisible( uint32 triangle ) const
    {
        const uint32 word = triangle / FitSolverInternal::kBitsPerWord;
        if ( word >= _visibleBits.size() )
            return false;
        return ( _visibleBits[word] & ( 1u << ( triangle % FitSolverInternal::kBitsPerWord ) ) ) != 0;
    }

    void FitPartResult::setTriangleVisible( uint32 triangle, bool bVisible )
    {
        const uint32 word = triangle / FitSolverInternal::kBitsPerWord;
        if ( word >= _visibleBits.size() )
            return;
        const uint32 bit = 1u << ( triangle % FitSolverInternal::kBitsPerWord );
        if ( bVisible )
            _visibleBits[word] |= bit;
        else
            _visibleBits[word] &= ~bit;
    }

    uint32 FitPartResult::hideTriangles( vector_reference<const uint8> triangleHiddenList )
    {
        uint32 hiddenCount = 0;
        for ( uint32 triangle = 0; triangle < _triangleCount && triangle < triangleHiddenList.size(); ++triangle )
        {
            if ( triangleHiddenList[triangle] == 0 || isTriangleVisible( triangle ) == false )
                continue;
            setTriangleVisible( triangle, false );
            ++hiddenCount;
        }
        _cutTriangleCount += hiddenCount;
        return hiddenCount;
    }

    void FitSolveState::addDisplacement( uint32 part, uint32 vertex, const float3& displacement )
    {
        FitPartState& partState = _parts[part];
        partState._displacements[vertex] += displacement;
        ++partState._displacementCounts[vertex];
    }

    FitSolver::FitSolver()
        : _operatorRegistry{}
        , _iterationCount{ FitSolverInternal::kDefaultIterationCount }
    {
        _operatorRegistry.registerDefaultOperators();
    }

    bool FitSolver::prepareState( const FitTables& tables, const FitInput& input, FitSolveState& outState, FitReport& outReport ) const
    {
        bool bValid = true;
        outState._parts.resize( input._parts.size() );
        vector<hashed_string> layerNames;
        for ( uint32 partIndex = 0; partIndex < input._parts.size(); ++partIndex )
        {
            const FitPartInput& partInput = input._parts[partIndex];
            FitPartState&       part      = outState._parts[partIndex];
            part._pInput                  = &partInput;
            const bool bInvalidPartInput  = partInput._pGeometry == nullptr || partInput._pFitData == nullptr || partInput._pGeometry->isValid() == false;
            if ( bInvalidPartInput )
            {
                StringBuilder<constant::buffer::kMax256> builder;
                builder.appendFormat( "part '%#' has no valid geometry or fit data", partInput._name.c_str() );
                outReport.addMessage( "Character.FitPartInvalid", builder.toString() );
                bValid = false;
                continue;
            }
            const FitLayerDef* pLayer = tables.findLayer( partInput._pFitData->getLayer() );
            part._pProfile            = tables.findProfile( partInput._pFitData->getProfile() );
            if ( pLayer == nullptr || part._pProfile == nullptr )
            {
                StringBuilder<constant::buffer::kMax256> builder;
                builder.appendFormat( "part '%#' names a layer or profile the fit tables do not have", partInput._name.c_str() );
                outReport.addMessage( "Character.FitPartProfileUnknown", builder.toString() );
                bValid = false;
                continue;
            }
            part._layerOrder                 = pLayer->_order;
            const optional<uint32> layerSlot = VectorUtil::findIndex<uint32>( layerNames, pLayer->_name );
            part._layerIndex                 = layerSlot.value_or( static_cast<uint32>( layerNames.size() ) );
            if ( layerSlot.has_value() == false )
                layerNames.push_back( pLayer->_name );

            const AppearanceGeometry& geometry = *partInput._pGeometry;
            part._bindPositions                = geometry._positionList;
            part._positionList                 = geometry._positionList;
            if ( geometry._normalList.size() == geometry._positionList.size() )
                part._normalList = geometry._normalList;
            else
                CharacterGeometryUtil::computeVertexNormals( geometry._positionList, geometry._indexList, part._normalList );
            part._displacements.assign( geometry.getVertexCount(), float3::Zero );
            part._displacementCounts.assign( geometry.getVertexCount(), 0 );
            part._coveredList.assign( geometry.getTriangleCount(), SW_FALSE );
            part._hiddenList.assign( geometry.getTriangleCount(), SW_FALSE );
            if ( input._pBindBones == nullptr )
                part._vertexRegions.assign( geometry.getVertexCount(), CharacterGeometryConstant::kNoGroup );
            SW_PROFILE_SCOPE( "Fit.prepare.falloff" );
            FitSolverInternal::computeFalloffAxes( geometry, input._pBindBones, part._falloffAxes );
        }
        if ( bValid == false )
            return false;
        if ( input._pBindBones != nullptr )
        {
            // 부품마다 입력 · 결과 칸이 따로라 나눠 돌린다(표 · 바인드 본은 읽기만 한다).
            SW_PROFILE_SCOPE( "Fit.prepare.regions" );
            engine::parallelFor( span<FitPartState>( outState._parts ), ParallelSchedule::serialBelow( 2 ), [&tables, &input]( uint32 /*partIndex*/, FitPartState& part )
            { tables.assignRegions( *part._pInput->_pGeometry, *input._pBindBones, part._vertexRegions ); } );
        }

        outState._layerSurfaces.clear();
        outState._layerSurfaces.resize( layerNames.size() );
        for ( uint32 partIndex = 0; partIndex < outState._parts.size(); ++partIndex )
        {
            FitPartState& part = outState._parts[partIndex];
            part._surfaceIndex = outState._layerSurfaces[part._layerIndex].addSurface( static_cast<uint16>( partIndex ), part._positionList,
                                                                                       part._pInput->_pGeometry->_indexList );
        }
        SW_PROFILE_SCOPE( "Fit.prepare.bvh" );
        engine::parallelFor( span<SurfaceBVH>( outState._layerSurfaces ), ParallelSchedule::serialBelow( 2 ), []( uint32 /*layerIndex*/, SurfaceBVH& surface )
        { surface.build(); } );
        return true;
    }

    void FitSolver::runPhase( FitPhase phase, const FitTables& tables, FitSolveState& state ) const
    {
        vector<const FitInteractionDef*> interactions;
        const uint32                     partCount = static_cast<uint32>( state._parts.size() );
        for ( uint32 inner = 0; inner < partCount; ++inner )
        {
            for ( uint32 outer = 0; outer < partCount; ++outer )
            {
                if ( FitSolverInternal::isInnerOuterPair( state, inner, outer ) == false )
                    continue;
                tables.collectInteractions( state._parts[inner]._pProfile->_name, state._parts[outer]._pProfile->_name, interactions );
                for ( const FitInteractionDef* pInteraction : interactions )
                {
                    const IFitOperator* pOperator = _operatorRegistry.findOperator( pInteraction->_operator );
                    if ( pOperator == nullptr || pOperator->getPhase() != phase )
                        continue;
                    FitPairContext pair;
                    pair._pInteraction = pInteraction;
                    pair._innerPart    = inner;
                    pair._outerPart    = outer;
                    pOperator->execute( state, pair );
                }
            }
        }
    }

    // 변형 → 보정 → 덮임 → 검증 → 결과의 순서가 곧 의미인 단계 본문이다. 단계마다 하는 일은 FitSolverInternal 의 함수로 뺐다.
    bool FitSolver::solve( const FitTables& tables, const FitInput& input, FitResult& outResult ) const
    {
        outResult._parts.clear();
        outResult._report = FitReport{};
        for ( const FitInteractionDef& interaction : tables.getInteractions() )
        {
            if ( _operatorRegistry.findOperator( interaction._operator ) == nullptr )
            {
                StringBuilder<constant::buffer::kMax256> builder;
                builder.appendFormat( "fit tables name unknown operator '%#'", interaction._operator.c_str() );
                outResult._report.addMessage( "Character.FitSolveOperatorUnknown", builder.toString() );
                return false;
            }
        }
        FitSolveState state;
        state._pReport    = &outResult._report;
        state._pTables    = &tables;
        state._pBindBones = input._pBindBones;
        {
            SW_PROFILE_SCOPE( "Fit.prepare" );
            if ( prepareState( tables, input, state, outResult._report ) == false )
                return false;
        }

        // 1) 변형: 야코비 방식이다. 쌍마다 변위를 쌓고 정점마다 평균을 한 번에 적용한다.
        for ( uint32 iteration = 0; iteration < _iterationCount; ++iteration )
        {
            FitSolverInternal::clearDisplacements( state );
            {
                SW_PROFILE_SCOPE( "Fit.deform" );
                runPhase( FitPhase::Deform, tables, state );
            }
            if ( FitSolverInternal::applyDisplacements( state ) == false )
                break;
            SW_PROFILE_SCOPE( "Fit.rebuild" );
            FitSolverInternal::rebuildMovedSurfaces( state );
        }

        // 2) 손 보정 조각: 체형 모프 가중치만큼 적용한다.
        FitSolverInternal::applyCorrectives( input, state );
        FitSolverInternal::rebuildMovedSurfaces( state );

        // 3) 덮임: 변형 뒤의 위치로 판정한다. 숨김 영역은 바깥 부품이 안쪽 부품에 적는다.
        {
            SW_PROFILE_SCOPE( "Fit.coverage" );
            runPhase( FitPhase::Coverage, tables, state );
            FitSolverInternal::markHiddenTriangles( tables, state );
        }

        // 4) 검증: 고치지 않고 보고만 한다.
        SW_PROFILE_SCOPE( "Fit.validate" );
        runPhase( FitPhase::Validate, tables, state );

        // 5) 결과
        const uint32 partCount = static_cast<uint32>( state._parts.size() );
        outResult._parts.resize( partCount );
        for ( uint32 partIndex = 0; partIndex < partCount; ++partIndex )
        {
            FitSolverInternal::extractPartResult( state._parts[partIndex], outResult._parts[partIndex] );
        }
        return true;
    }
} // namespace sw
