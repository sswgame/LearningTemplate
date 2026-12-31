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
                const int32 innerOrder = state._listPart[inner]._layerOrder;
                const int32 outerOrder = state._listPart[outer]._layerOrder;
                return innerOrder < outerOrder || ( innerOrder == outerOrder && inner < outer );
            }

            /** @brief 가중치가 가장 큰 본입니다. 가중치가 모두 0 이면 비어 있습니다. */
            static optional<uint32> findDominantJoint( const MeshSkinVertex& skin )
            {
                optional<uint32> bestJoint;
                float32          bestWeight = 0.0f;
                for ( uint32 slot = 0; slot < MeshSkinVertex::kMaxInfluence; ++slot )
                {
                    if ( skin._arrWeight[slot] > bestWeight )
                    {
                        bestWeight = skin._arrWeight[slot];
                        bestJoint  = static_cast<uint32>( skin._arrJoint[slot] );
                    }
                }
                return bestJoint;
            }

            /** @brief 정점마다 감쇠 축을 구합니다. 주 본에서 첫 자식(없으면 부모에서 그 본)으로 가는 방향입니다. 스킨이 없으면 0 입니다. */
            static void computeFalloffAxes( const AppearanceGeometry& geometry, const CharacterBoneArray* pBones, vector<float3>& outListAxis )
            {
                outListAxis.assign( geometry.getVertexCount(), float3::Zero );
                if ( pBones == nullptr || geometry.isSkinned() == false )
                    return;
                const uint32   boneCount = pBones->getBoneCount();
                vector<float3> listBoneAxis( boneCount, float3::Zero );
                for ( uint32 boneIndex = 0; boneIndex < boneCount; ++boneIndex )
                {
                    const float3 bonePosition = pBones->_listModel[boneIndex].getTranslation();
                    for ( uint32 childIndex = boneIndex + 1; childIndex < boneCount; ++childIndex )
                    {
                        if ( pBones->_listParent[childIndex] != static_cast<int32>( boneIndex ) )
                            continue;
                        listBoneAxis[boneIndex] = CharacterGeometryUtil::makeUnitOr( pBones->_listModel[childIndex].getTranslation() - bonePosition, float3::Zero );
                        break;
                    }
                    const int32 parentIndex = pBones->_listParent[boneIndex];
                    if ( listBoneAxis[boneIndex] == float3::Zero && parentIndex >= 0 )
                        listBoneAxis[boneIndex] = CharacterGeometryUtil::makeUnitOr( bonePosition - pBones->_listModel[static_cast<size_t>( parentIndex )].getTranslation(), float3::Zero );
                }
                for ( uint32 vertex = 0; vertex < geometry.getVertexCount(); ++vertex )
                {
                    const optional<uint32> joint = findDominantJoint( geometry._listSkin[vertex] );
                    if ( joint.has_value() && *joint < boneCount )
                        outListAxis[vertex] = listBoneAxis[*joint];
                }
            }

            static float32 findMorphWeight( const FitSolver& input, const hashed_string& morph )
            {
                if ( morph.empty() )
                    return 1.0f;
                const RigNamedWeight* pMorphWeight = VectorUtil::findBy<&RigNamedWeight::_name>( input._listMorphWeight, morph );
                return pMorphWeight != nullptr ? pMorphWeight->_weight : 0.0f;
            }

            /** @brief 움직인 부품의 위치를 겹 표면에 옮겨 적습니다. BVH 는 그 겹을 물을 때 다시 만듭니다(`FitSolveState::updateLayerSurface`). */
            static void updateMovedSurfaces( FitSolveState& state )
            {
                for ( FitSolveState::PartState& part : state._listPart )
                {
                    if ( part._bMoved == SW_FALSE )
                        continue;
                    state._listLayerSurface[part._layerIndex].setSurfacePositions( part._surfaceIndex, part._listPosition );
                    part._bMoved = SW_FALSE;
                }
            }

            /** @brief 부품마다 변위 누적을 비웁니다(반복의 시작). */
            static void clearDisplacements( FitSolveState& state )
            {
                for ( FitSolveState::PartState& part : state._listPart )
                {
                    std::fill( part._listDisplacement.begin(), part._listDisplacement.end(), float3::Zero );
                    std::fill( part._listDisplacementCount.begin(), part._listDisplacementCount.end(), 0u );
                }
            }

            /** @brief 쌓은 변위를 정점마다 평균해 한 번에 적용합니다(야코비). 움직인 정점이 있으면 true 입니다. */
            [[nodiscard]] static bool applyDisplacements( FitSolveState& state )
            {
                bool bAnyMoved = false;
                for ( FitSolveState::PartState& part : state._listPart )
                {
                    for ( size_t vertex = 0; vertex < part._listPosition.size(); ++vertex )
                    {
                        const uint32 count = part._listDisplacementCount[vertex];
                        if ( count == 0 )
                            continue;
                        const float3 displacement = part._listDisplacement[vertex] * ( 1.0f / static_cast<float32>( count ) );
                        if ( displacement.getLengthSquared() <= kMinDisplacementSquared )
                            continue;
                        part._listPosition[vertex] += displacement;
                        part._bMoved = SW_TRUE;
                        bAnyMoved    = true;
                    }
                }
                return bAnyMoved;
            }

            /** @brief 손 보정 조각을 체형 모프 가중치만큼 적용합니다. */
            static void applyCorrectives( const FitSolver& input, FitSolveState& state )
            {
                for ( FitSolveState::PartState& part : state._listPart )
                {
                    for ( const FitCorrectiveDef& corrective : part._pInput->_pFitData->getCorrectives() )
                    {
                        const float32 weight = findMorphWeight( input, corrective._morph );
                        if ( weight == 0.0f )
                            continue;
                        for ( const FitCorrectiveDelta& delta : corrective._listDelta )
                        {
                            if ( delta._vertex >= part._listPosition.size() )
                                continue;
                            part._listPosition[delta._vertex] += delta._offset * weight;
                            part._bMoved = SW_TRUE;
                        }
                    }
                }
            }

            /** @brief 숨김 영역을 가진 바깥 부품이 안쪽 부품의 삼각형 중 꼭짓점이 모두 그 영역에 있는 것을 지울 것으로 적습니다. */
            static void markHiddenTriangles( const FitTables& tables, FitSolveState& state )
            {
                const uint32 partCount = static_cast<uint32>( state._listPart.size() );
                for ( uint32 outer = 0; outer < partCount; ++outer )
                {
                    const vector<hashed_string>& listHiddenRegion = state._listPart[outer]._pInput->_pFitData->getHiddenRegions();
                    if ( listHiddenRegion.empty() )
                        continue;
                    vector<uint16> listHiddenIndex;
                    for ( const hashed_string& region : listHiddenRegion )
                    {
                        // 표에 없는 영역은 부품 검증(`FitPartDef::validate`)이 이미 알렸다 — 숨길 것이 없다.
                        const optional<uint32> regionIndex = tables.findRegionIndex( region );
                        if ( regionIndex.has_value() )
                            listHiddenIndex.push_back( static_cast<uint16>( *regionIndex ) );
                    }
                    for ( uint32 inner = 0; inner < partCount; ++inner )
                    {
                        if ( isInnerOuterPair( state, inner, outer ) == false )
                            continue;
                        FitSolveState::PartState& innerPart = state._listPart[inner];
                        const AppearanceGeometry& geometry  = *innerPart._pInput->_pGeometry;
                        for ( uint32 triangle = 0; triangle < geometry.getTriangleCount(); ++triangle )
                        {
                            bool bAllHidden = true;
                            for ( uint32 corner = 0; corner < 3 && bAllHidden; ++corner )
                            {
                                const uint16 region = innerPart._listVertexRegion[geometry.getCornerVertexIndex( triangle, corner )];
                                bAllHidden          = VectorUtil::contains( listHiddenIndex, region );
                            }
                            if ( bAllHidden )
                                innerPart._listCovered[triangle] = SW_TRUE;
                        }
                    }
                }
            }

            /** @brief 부품마다 풀이 상태를 채우고 겹마다 표면을 모읍니다. 입력이 틀리면 보고에 문장을 남기고 false 입니다. */
            [[nodiscard]] static bool prepareState( const FitTables& tables, const FitSolver& input, FitSolveState& outState, FitReport& outReport )
            {
                bool bValid = true;
                outState._listPart.resize( input._listPart.size() );
                vector<hashed_string> listLayerName;
                for ( uint32 partIndex = 0; partIndex < input._listPart.size(); ++partIndex )
                {
                    const FitPartInput&       partInput = input._listPart[partIndex];
                    FitSolveState::PartState& part      = outState._listPart[partIndex];
                    part._pInput                        = &partInput;
                    const bool bInvalidPartInput        = partInput._pGeometry == nullptr || partInput._pFitData == nullptr || partInput._pGeometry->isValid() == false;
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
                    const optional<uint32> layerSlot = VectorUtil::findIndex<uint32>( listLayerName, pLayer->_name );
                    part._layerIndex                 = layerSlot.value_or( static_cast<uint32>( listLayerName.size() ) );
                    if ( layerSlot.has_value() == false )
                        listLayerName.push_back( pLayer->_name );

                    const AppearanceGeometry& geometry = *partInput._pGeometry;
                    part._listBindPosition             = geometry._listPosition;
                    part._listPosition                 = geometry._listPosition;
                    if ( geometry._listNormal.size() == geometry._listPosition.size() )
                        part._listNormal = geometry._listNormal;
                    else
                        CharacterGeometryUtil::computeVertexNormals( geometry._listPosition, geometry._listIndex, part._listNormal );
                    part._listDisplacement.assign( geometry.getVertexCount(), float3::Zero );
                    part._listDisplacementCount.assign( geometry.getVertexCount(), 0 );
                    part._listCovered.assign( geometry.getTriangleCount(), SW_FALSE );
                    if ( input._pBindBones == nullptr )
                        part._listVertexRegion.assign( geometry.getVertexCount(), AppearanceGeometry::kNoGroup );
                    SW_PROFILE_SCOPE( "Fit.prepare.falloff" );
                    computeFalloffAxes( geometry, input._pBindBones, part._listFalloffAxis );
                }
                if ( bValid == false )
                    return false;
                if ( input._pBindBones != nullptr )
                {
                    // 부품마다 입력 · 결과 칸이 따로라 나눠 돌린다(표 · 바인드 본은 읽기만 한다).
                    SW_PROFILE_SCOPE( "Fit.prepare.regions" );
                    EngineThreadAccess::parallelFor( span<FitSolveState::PartState>( outState._listPart ), ParallelSchedule::serialBelow( 2 ), [&tables, &input]( uint32 /*partIndex*/, FitSolveState::PartState& part )
                    { tables.assignRegions( *part._pInput->_pGeometry, *input._pBindBones, part._listVertexRegion ); } );
                }

                outState._listLayerSurface.clear();
                outState._listLayerSurface.resize( listLayerName.size() );
                for ( uint32 partIndex = 0; partIndex < outState._listPart.size(); ++partIndex )
                {
                    FitSolveState::PartState& part = outState._listPart[partIndex];
                    part._surfaceIndex             = outState._listLayerSurface[part._layerIndex].addSurface( static_cast<uint16>( partIndex ), part._listPosition,
                                                                                                              part._pInput->_pGeometry->_listIndex );
                }
                return true;
            }

            /** @brief 연산 하나를 걸 짝입니다. */
            struct PhaseStep
            {
                const IFitOperator*       _pOperator{ nullptr };
                IFitOperator::PairContext _pair{};
            };

            /** @brief @p listStep 이 물을 겹들의 낡은 BVH 를 겹마다 나눠 짓습니다. 여기서 빠진 겹은 연산이 물을 때 짓습니다(`FitSolveState::updateLayerSurface`). */
            static void buildAskedSurfaces( const vector<PhaseStep>& listStep, FitSolveState& state )
            {
                SW_PROFILE_SCOPE( "Fit.bvh" );
                vector<uint32> listAskedPart;
                for ( const PhaseStep& step : listStep )
                {
                    step._pOperator->collectAskedParts( state, step._pair, listAskedPart );
                }
                vector<SurfaceBVH*> listSurface;
                for ( const uint32 part : listAskedPart )
                {
                    SurfaceBVH* const pSurface = &state._listLayerSurface[state._listPart[part]._layerIndex];
                    if ( VectorUtil::contains( listSurface, pSurface ) == false )
                        listSurface.push_back( pSurface );
                }
                // 겹 하나를 스레드 하나만 받는다(위에서 겹치지 않게 모았다). 본문은 제 겹의 BVH 만 읽고 쓴다.
                EngineThreadAccess::parallelFor( span<SurfaceBVH*>( listSurface ), ParallelSchedule::serialBelow( 2 ), []( uint32 /*index*/, SurfaceBVH*& pSurface )
                { pSurface->build(); } );
            }

            /** @brief 안쪽 · 바깥 쌍마다 상호작용 테이블의 연산 가운데 단계가 @p phase 인 것을 겁니다. */
            static void runPhase( FitPhase phase, const FitTables& tables, FitSolveState& state )
            {
                vector<PhaseStep>                listStep;
                vector<const FitInteractionDef*> listInteraction;
                const uint32                     partCount = static_cast<uint32>( state._listPart.size() );
                for ( uint32 inner = 0; inner < partCount; ++inner )
                {
                    for ( uint32 outer = 0; outer < partCount; ++outer )
                    {
                        if ( isInnerOuterPair( state, inner, outer ) == false )
                            continue;
                        tables.collectInteractions( state._listPart[inner]._pProfile->_name, state._listPart[outer]._pProfile->_name, listInteraction );
                        for ( const FitInteractionDef* pInteraction : listInteraction )
                        {
                            const IFitOperator* pOperator = IFitOperator::find( pInteraction->_operator );
                            if ( pOperator == nullptr || pOperator->getPhase() != phase )
                                continue;
                            listStep.push_back( PhaseStep{
                                pOperator, IFitOperator::PairContext{ pInteraction, inner, outer }
                            } );
                        }
                    }
                }
                buildAskedSurfaces( listStep, state );
                for ( const PhaseStep& step : listStep )
                {
                    step._pOperator->execute( state, step._pair );
                }
            }

            /**
             * @brief 부품 하나의 결과를 만듭니다(정점 영역 표는 결과로 옮긴다). 숨김 영역(작가의 마스크 — 덮임 거리 밖의 헐렁한 옷 밑도 지운다)이거나 덮인 삼각형을 지우되, 남는 삼각형과 정점을 나누면 남깁니다(경계 한 겹).
             * @details 언리얼 Mutable 의 마스크 · 메시 클립과 같은 자리다. 경계 한 겹은 옷 끝과 영역 경계가 정확히 맞지 않는 손목 · 목둘레의 틈을 막고, 피팅이 바깥 겹을 그 바깥으로 밀어 뚫고 나오지 않는다.
             */
            static void extractPartResult( FitSolveState::PartState& part, FitPartResult& outResult )
            {
                const AppearanceGeometry& geometry = *part._pInput->_pGeometry;
                outResult._name                    = part._pInput->_name;
                outResult.initialize( geometry.getTriangleCount(), static_cast<uint32>( part._listPosition.size() ) );
                outResult._listVertexRegion = std::move( part._listVertexRegion ); // 상태는 결과를 낸 뒤 버린다 — 굽기 쪽 숨김 영역이 다시 구하지 않는다
                for ( size_t vertex = 0; vertex < part._listPosition.size(); ++vertex )
                {
                    outResult._listVertexDelta[vertex] = part._listPosition[vertex] - part._listBindPosition[vertex];
                }
                vector<uint8> listTouchesKept( geometry.getVertexCount(), SW_FALSE );
                for ( uint32 triangle = 0; triangle < outResult._triangleCount; ++triangle )
                {
                    if ( part._listCovered[triangle] == SW_TRUE )
                        continue;
                    for ( uint32 corner = 0; corner < 3; ++corner )
                    {
                        listTouchesKept[geometry.getCornerVertexIndex( triangle, corner )] = SW_TRUE;
                    }
                }
                for ( uint32 triangle = 0; triangle < outResult._triangleCount; ++triangle )
                {
                    bool bCut = part._listCovered[triangle] == SW_TRUE;
                    for ( uint32 corner = 0; corner < 3 && bCut; ++corner )
                    {
                        bCut = listTouchesKept[geometry.getCornerVertexIndex( triangle, corner )] == SW_FALSE;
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
        _listVisibleBit.assign( ( triangleCount + FitSolverInternal::kBitsPerWord - 1 ) / FitSolverInternal::kBitsPerWord, 0xFFFFFFFFu );
        const uint32 tailBits = triangleCount % FitSolverInternal::kBitsPerWord;
        if ( tailBits != 0 )
            _listVisibleBit.back() &= ( 1u << tailBits ) - 1u;
        _listVertexDelta.assign( vertexCount, float3::Zero );
    }

    bool FitPartResult::isTriangleVisible( uint32 triangle ) const
    {
        const uint32 word = triangle / FitSolverInternal::kBitsPerWord;
        if ( word >= _listVisibleBit.size() )
            return false;
        return ( _listVisibleBit[word] & ( 1u << ( triangle % FitSolverInternal::kBitsPerWord ) ) ) != 0;
    }

    void FitPartResult::setTriangleVisible( uint32 triangle, bool bVisible )
    {
        const uint32 word = triangle / FitSolverInternal::kBitsPerWord;
        if ( word >= _listVisibleBit.size() )
            return;
        const uint32 bit = 1u << ( triangle % FitSolverInternal::kBitsPerWord );
        if ( bVisible )
            _listVisibleBit[word] |= bit;
        else
            _listVisibleBit[word] &= ~bit;
    }

    uint32 FitPartResult::hideTriangles( vector_reference<const uint8> listTriangleHidden )
    {
        uint32 hiddenCount = 0;
        for ( uint32 triangle = 0; triangle < _triangleCount && triangle < listTriangleHidden.size(); ++triangle )
        {
            if ( listTriangleHidden[triangle] == 0 || isTriangleVisible( triangle ) == false )
                continue;
            setTriangleVisible( triangle, false );
            ++hiddenCount;
        }
        _cutTriangleCount += hiddenCount;
        return hiddenCount;
    }

    void FitSolveState::addDisplacement( uint32 part, uint32 vertex, const float3& displacement )
    {
        PartState& partState = _listPart[part];
        partState._listDisplacement[vertex] += displacement;
        ++partState._listDisplacementCount[vertex];
    }

    const SurfaceBVH& FitSolveState::updateLayerSurface( uint32 part )
    {
        SurfaceBVH& surface = _listLayerSurface[_listPart[part]._layerIndex];
        surface.build(); // 바뀐 표면이 없으면 그대로다
        return surface;
    }

    // 변형 → 보정 → 덮임 → 검증 → 결과의 순서가 곧 의미인 단계 본문이다. 단계마다 하는 일은 FitSolverInternal 의 함수로 뺐다.
    bool FitSolver::solve( const FitTables& tables, FitResult& outResult ) const
    {
        outResult._listPart.clear();
        outResult._report = FitReport{};
        for ( const FitInteractionDef& interaction : tables.getInteractions() )
        {
            if ( IFitOperator::find( interaction._operator ) == nullptr )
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
        state._pBindBones = _pBindBones;
        {
            SW_PROFILE_SCOPE( "Fit.prepare" );
            if ( FitSolverInternal::prepareState( tables, *this, state, outResult._report ) == false )
                return false;
        }

        // 1) 변형: 야코비 방식이다. 쌍마다 변위를 쌓고 정점마다 평균을 한 번에 적용한다.
        for ( uint32 iteration = 0; iteration < FitSolverInternal::kDefaultIterationCount; ++iteration )
        {
            FitSolverInternal::clearDisplacements( state );
            {
                SW_PROFILE_SCOPE( "Fit.deform" );
                FitSolverInternal::runPhase( FitPhase::Deform, tables, state );
            }
            if ( FitSolverInternal::applyDisplacements( state ) == false )
                break;
            FitSolverInternal::updateMovedSurfaces( state );
        }

        // 2) 손 보정 조각: 체형 모프 가중치만큼 적용한다.
        FitSolverInternal::applyCorrectives( *this, state );
        FitSolverInternal::updateMovedSurfaces( state );

        // 3) 덮임: 변형 뒤의 위치로 판정한다. 바깥 부품의 숨김 영역을 먼저 적어, 이미 지울 삼각형에는 광선을 쏘지 않는다.
        {
            SW_PROFILE_SCOPE( "Fit.coverage" );
            FitSolverInternal::markHiddenTriangles( tables, state );
            FitSolverInternal::runPhase( FitPhase::Coverage, tables, state );
        }

        // 4) 검증: 고치지 않고 보고만 한다.
        SW_PROFILE_SCOPE( "Fit.validate" );
        FitSolverInternal::runPhase( FitPhase::Validate, tables, state );

        // 5) 결과
        const uint32 partCount = static_cast<uint32>( state._listPart.size() );
        outResult._listPart.resize( partCount );
        for ( uint32 partIndex = 0; partIndex < partCount; ++partIndex )
        {
            FitSolverInternal::extractPartResult( state._listPart[partIndex], outResult._listPart[partIndex] );
        }
        return true;
    }
} // namespace sw
