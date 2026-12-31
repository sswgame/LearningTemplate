#include "pch.h"

#include "Engine/World/Character/Fit/CharacterLODSettings.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"
#include "Core/String/StringBuilder.h"

#include "Engine/Base/EngineThreadAccess.h"
#include "Engine/Data/Asset/EngineDefaultAssetsSubsystem.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetTypeAutoRegister.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Data/Serialization/Compose/DataDocumentUtil.h"
#include "Engine/Data/Serialization/XML/XMLDocument.h"
#include "Engine/Data/Serialization/XML/XMLFields.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/System/Config/EngineDefaultAssets.h"
#include "Engine/System/Config/EngineDefaultSettings.h"

#include "Foundation/Reflection/ReflectionValidation.h"

#include <meshoptimizer.h>

namespace sw
{
    bool CharacterLODSettings::loadFromDetachedText( string_view xml, string_view sourceLabel )
    {
        return StagedRead::into( *this, [&]( CharacterLODSettings& staged )
        {
            return DataDocumentUtil::loadDetachedDocument( xml, sourceLabel, "CharacterLODSettings", staged, &CharacterLODSettings::parseRoot );
        } );
    }

    bool CharacterLODSettings::loadFromAsset( const AssetID& assetID )
    {
        return StagedRead::into( *this, [&assetID]( CharacterLODSettings& staged )
        {
            return DataDocumentUtil::loadAssetDocument( assetID, "CharacterLODSettings", staged, &CharacterLODSettings::parseRoot );
        } );
    }

    // 기동이 한 번 읽는다. 표는 엔진 기본 데이터이고 합친 메시의 캐시 키에 들지 않는다(표를 고치면 다시 시작한다).
    const CharacterLODSettings& CharacterLODSettings::getLoaded( const EngineDefaultAssetsSubsystem& startup )
    {
        return startup.getSettings<EngineDefaultSettings<CharacterLODSettings, &EngineDefaultAssets::_characterLODSettings>>();
    }

    bool CharacterLODSettings::parseRoot( const XMLNode& root, ValidationContext& context )
    {
        // 판정은 문맥에 적고 읽기를 멈추는 자리에서 낸다.
        auto [settings, bRead] = XMLFields::readProperties<CharacterLODSettings>( root, context );
        if ( bRead == false )
            return false;
        float32 previousRatio = 1.0f;
        for ( size_t levelIndex = 0; levelIndex < settings._listLevel.size(); ++levelIndex )
        {
            // 단계가 낮아질수록 비율이 작아져야 한다. 칸 · 범위는 PROPERTY 가 보고 여기서는 앞 단계와의 관계만 본다.
            const float32 ratio = settings._listLevel[levelIndex]._triangleRatio;
            if ( ( 0.0f < ratio && ratio < previousRatio ) == false )
            {
                context.addError( "CharacterMeshLOD.SettingsLevelInvalid", "level %# needs triangle_ratio in (0, previous level)", static_cast<uint32>( levelIndex ) + 1u );
                return false;
            }
            previousRatio = ratio;
        }
        _listLevel = std::move( settings._listLevel );
        return true;
    }

    namespace
    {
        // meshoptimizer 의 임시 할당을 엔진 할당기로 돌린다. 다른 meshopt 호출과 겹치면 안 돼 모듈을 올릴 때 건다(판 1.3 `meshopt_setAllocator` — "not thread safe").
        // 출처: https://github.com/zeux/meshoptimizer/blob/v1.3/src/meshoptimizer.h
        [[maybe_unused]] const bool s_bLibraryAllocatorRouted = []
        {
            meshopt_setAllocator( &Memory::allocate, &Memory::free );
            return true;
        }();

        struct CharacterLODSettingsInternal
        {
            /**
             * @brief `selectRangeVertices` 가 따라 하는 meshoptimizer 단순화 내부(위치 묶음 · 축 끝 · 조각 오차 · 번호 차례)를 검증한 판입니다(1.3).
             * @details 올리면 아래가 컴파일되지 않는다. `TestCharacterLODSettings` 의 RangeVerticesMatchWholeMeshSimplification 으로 가정을 다시 검증한 뒤 이 값을 새 판으로 바꾼다.
             */
            static constexpr int kVerifiedLibraryVersion = 1030;
            static_assert( MESHOPTIMIZER_VERSION == kVerifiedLibraryVersion, "meshoptimizer 판이 바뀌었다: selectRangeVertices 가정을 다시 검증한다" );

            /** @brief 지역 정점 하나에 싣는 float 수입니다(위치 3 + 법선 3). */
            static constexpr size_t kPackedFloatCount = 6u;
            /** @brief 지역 정점 안 법선의 자리입니다. */
            static constexpr size_t kPackedNormalOffset = 3u;
            /** @brief 위치가 같은 정점 묶음이 이 수 이상이면 조각 반지름이 0 이 아닐 수 있다(아래 `selectRangeVertices`). */
            static constexpr uint32 kRoundedClassSize = 3u;

            /**
             * @brief 범위 하나의 단순화 입력 정점입니다 — LOD 0 정점 중 단순화 결과를 바꾸지 않고 남길 수 있는 부분 집합을 LOD 0 번호 차례로 모은다.
             * @details 비었으면(`_listGlobalVertex` 가 빈) 메시 정점을 그대로 쓴다. 부분 집합이 왜 같은 결과를 내는지는 `selectRangeVertices` 에 있다.
             */
            struct RangeVertexView
            {
                vector<float32> _listPacked{};       ///< 지역 정점마다 위치 3 + 법선 3
                vector<uint32>  _listGlobalVertex{}; ///< 지역 번호 → LOD 0 정점 번호(늘어나는 차례)
                vector<uint32>  _listLocalIndex{};   ///< 범위 인덱스를 지역 번호로 바꾼 것
            };

            /** @brief 인덱스 범위 하나(구간 또는 메시 전체)의 단순화 입력입니다. 단계마다 같아 한 번 만들어 모든 단계가 함께 읽는다. */
            struct RangeInput
            {
                uint32          _firstIndex{ 0 }; ///< LOD 0 인덱스 흐름 안 시작
                uint32          _indexCount{ 0 }; ///< LOD 0 인덱스 수
                RangeVertexView _view{};          ///< 단순화 입력 정점
            };

            /** @brief 단계 하나에서 범위 하나의 규칙과 단순화 결과입니다. */
            struct RangeResult
            {
                CharacterLODLevelRule _rule{};                     ///< 이 범위에 쓴 규칙(구간 규칙을 곱한 표 값)
                vector<uint32>        _listIndex{};                ///< 남은 인덱스(번호는 `finishRange` 전에는 입력 정점, 뒤에는 LOD 0 정점)
                float32               _error{ 0.0f };              ///< 단순화 오차(메시 크기에 대한 비율)
                uint8                 _bDropped{ SW_FALSE };       ///< 구간 규칙이 이 단계부터 뺐다(빈 범위)
                uint8                 _bReachedTarget{ SW_FALSE }; ///< 목표 삼각형 수까지 줄였다. 거짓이면 허용 오차에 막혀 멈췄다
            };

            /** @brief 메시 전체에서 위치가 같은 정점 묶음과 축 끝 정점입니다. 범위마다 지역 정점을 고를 때 함께 읽는다. */
            struct PositionClasses
            {
                vector<uint32> _listCanonical{}; ///< 정점 → 위치가 같은(float ==) 첫 정점(`meshopt_generatePositionRemap`, 단순화 안의 `buildPositionRemap` 과 같은 판정)
                vector<uint32> _listClassSize{}; ///< 첫 정점 번호마다 그 묶음의 정점 수
                vector<uint32> _listExtreme{};   ///< 축마다 가장 작은 · 가장 큰 값을 처음 가진 정점(단순화 안의 `rescalePositions` 가 그 값을 고른다)
            };

            static void populatePositionClasses( const vector<MeshVertex>& listVertex, PositionClasses& outClasses )
            {
                const size_t vertexCount = listVertex.size();
                outClasses._listCanonical.resize( vertexCount );
                meshopt_generatePositionRemap( outClasses._listCanonical.data(), &listVertex[0]._arrPosition[0], vertexCount, sizeof( MeshVertex ) );
                outClasses._listClassSize.assign( vertexCount, 0u );
                for ( const uint32 canonical : outClasses._listCanonical )
                {
                    ++outClasses._listClassSize[canonical];
                }
                // 단순화와 같은 비교(`minv > v` · `maxv < v`, 처음 값은 ±FLT_MAX)로 고른다 — 같은 값(-0 과 +0)이 여럿이면 처음 정점의 비트가 오프셋이 된다.
                float32 arrMin[3] = { MathUtil::kMaxFloat, MathUtil::kMaxFloat, MathUtil::kMaxFloat };
                float32 arrMax[3] = { MathUtil::kMinFloat, MathUtil::kMinFloat, MathUtil::kMinFloat };
                uint32  arrMinVertex[3]{ constant::InvalidIndex::kUint32, constant::InvalidIndex::kUint32, constant::InvalidIndex::kUint32 };
                uint32  arrMaxVertex[3]{ constant::InvalidIndex::kUint32, constant::InvalidIndex::kUint32, constant::InvalidIndex::kUint32 };
                for ( size_t vertex = 0; vertex < vertexCount; ++vertex )
                {
                    for ( size_t axis = 0; axis < 3u; ++axis )
                    {
                        const float32 value = listVertex[vertex]._arrPosition[axis];
                        if ( arrMin[axis] > value )
                        {
                            arrMin[axis]       = value;
                            arrMinVertex[axis] = static_cast<uint32>( vertex );
                        }
                        if ( arrMax[axis] < value )
                        {
                            arrMax[axis]       = value;
                            arrMaxVertex[axis] = static_cast<uint32>( vertex );
                        }
                    }
                }
                outClasses._listExtreme.clear();
                for ( size_t axis = 0; axis < 3u; ++axis )
                {
                    if ( arrMinVertex[axis] != constant::InvalidIndex::kUint32 )
                        outClasses._listExtreme.push_back( arrMinVertex[axis] );
                    if ( arrMaxVertex[axis] != constant::InvalidIndex::kUint32 )
                        outClasses._listExtreme.push_back( arrMaxVertex[axis] );
                }
            }

            /**
             * @brief @p inoutRange 의 단순화 입력 정점을 고릅니다. 모든 정점이 남으면 비워 메시 정점을 그대로 쓰게 둔다.
             * @details 메시 전체를 넘기던 단순화(meshoptimizer 1.3 `meshopt_simplifyEdge`)가 범위가 쓰지 않는 정점을 보는 자리는 넷이고, 각각을 그대로 내는 정점을 남긴다.
             *          (1) 위치가 같은 정점 묶음(`buildPositionRemap`) — 이음매 판정 · 조각 반지름이 묶음 전체를 본다. 범위가 쓰는 정점의 묶음은 다른 구간 정점까지 통째로 남긴다.
             *          (2) 축 끝 값(`rescalePositions`) — 오프셋 · 배율이 정점 전체의 최소 · 최대다. 그 값을 처음 가진 정점의 묶음을 남긴다.
             *          (3) 조각 오차(`buildComponents` · `measureComponents`, prune 만) — 쓰지 않는 묶음도 조각 하나라 첫 다음 오차(가장 작은 반지름)와 청소 단계의 최대 오차에 든다.
             *              정점 하나 · 둘인 묶음의 반지름은 정확히 0 이다(합 v · 2v 와 나눗셈이 반올림 없이 v). 셋 이상은 반올림으로 0 이 아닐 수 있어 모두 남기고, 0 인 묶음은 하나만 남긴다.
             *          (4) 번호 차례(`pickEdgeCollapses` 의 `remap[i1] > remap[i0]`, 정점 순회 차례, `meshopt_optimizeVertexCache` 의 막다른 길 순회) — 지역 번호를 LOD 0 차례로 매겨 그대로다.
             *          그 밖의 정점은 변이 없어 인접 · 붕괴 · 쿼드릭에 들지 않는다. 결과 동일성은 `TestCharacterLODSettings` 가 메시 전체 입력의 기준 구현과 견준다.
             */
            static void selectRangeVertices( const Mesh& mesh, const PositionClasses& classes, bool bPruneUsed, RangeInput& inoutRange )
            {
                RangeVertexView& view = inoutRange._view;
                view                  = RangeVertexView{};
                if ( inoutRange._indexCount == 0 )
                    return;
                const vector<MeshVertex>& listVertex    = mesh.getCPUView().getVertices();
                const size_t              vertexCount   = listVertex.size();
                const uint32*             pSource       = mesh.getIndices().data() + inoutRange._firstIndex;
                const vector<uint32>&     listCanonical = classes._listCanonical;
                // 첫 정점 번호마다 남길지(묶음 단위로 남긴다).
                vector<uint8> listKeepClass( vertexCount, SW_FALSE );
                for ( uint32 index = 0; index < inoutRange._indexCount; ++index )
                {
                    listKeepClass[listCanonical[pSource[index]]] = SW_TRUE;
                }
                for ( const uint32 vertex : classes._listExtreme )
                {
                    listKeepClass[listCanonical[vertex]] = SW_TRUE;
                }
                if ( bPruneUsed )
                {
                    bool bZeroClassKept = false;
                    for ( size_t vertex = 0; vertex < vertexCount; ++vertex )
                    {
                        const bool bSkippedClass = listCanonical[vertex] == vertex && listKeepClass[vertex] == SW_FALSE;
                        if ( bSkippedClass == false )
                            continue;
                        if ( classes._listClassSize[vertex] >= kRoundedClassSize )
                        {
                            listKeepClass[vertex] = SW_TRUE;
                        }
                        else if ( bZeroClassKept == false )
                        {
                            listKeepClass[vertex] = SW_TRUE;
                            bZeroClassKept        = true;
                        }
                    }
                }
                size_t keptCount = 0;
                for ( size_t vertex = 0; vertex < vertexCount; ++vertex )
                {
                    keptCount += listKeepClass[listCanonical[vertex]] == SW_TRUE ? 1u : 0u;
                }
                if ( keptCount == vertexCount )
                    return;
                vector<uint32> listLocal( vertexCount, constant::InvalidIndex::kUint32 );
                view._listGlobalVertex.reserve( keptCount );
                view._listPacked.reserve( keptCount * kPackedFloatCount );
                for ( size_t vertex = 0; vertex < vertexCount; ++vertex )
                {
                    if ( listKeepClass[listCanonical[vertex]] == SW_FALSE )
                        continue;
                    listLocal[vertex] = static_cast<uint32>( view._listGlobalVertex.size() );
                    view._listGlobalVertex.push_back( static_cast<uint32>( vertex ) );
                    const MeshVertex& source = listVertex[vertex];
                    view._listPacked.insert( view._listPacked.end(), source._arrPosition, source._arrPosition + kPackedNormalOffset );
                    view._listPacked.insert( view._listPacked.end(), source._arrNormal, source._arrNormal + ( kPackedFloatCount - kPackedNormalOffset ) );
                }
                view._listLocalIndex.resize( inoutRange._indexCount );
                for ( uint32 index = 0; index < inoutRange._indexCount; ++index )
                {
                    view._listLocalIndex[index] = listLocal[pSource[index]];
                }
            }

            /** @brief @p input 을 @p inoutRange 의 규칙으로, 허용 오차만 @p maxError 로 단순화해 결과 칸을 채웁니다. */
            static void simplifyRange( const Mesh& mesh, const RangeInput& input, float32 maxError, RangeResult& inoutRange )
            {
                inoutRange._listIndex.clear();
                inoutRange._error          = 0.0f;
                inoutRange._bReachedTarget = SW_TRUE;
                const uint32 indexCount    = input._indexCount;
                if ( inoutRange._bDropped == SW_TRUE || indexCount == 0 )
                    return;
                const CharacterLODLevelRule& rule                = inoutRange._rule;
                const RangeVertexView&       view                = input._view;
                const vector<MeshVertex>&    listVertex          = mesh.getCPUView().getVertices();
                const bool                   bLocal              = view._listGlobalVertex.empty() == false;
                const float32*               pPosition           = bLocal ? view._listPacked.data() : &listVertex[0]._arrPosition[0];
                const float32*               pNormal             = bLocal ? view._listPacked.data() + kPackedNormalOffset : &listVertex[0]._arrNormal[0];
                const size_t                 vertexStride        = bLocal ? kPackedFloatCount * sizeof( float32 ) : sizeof( MeshVertex );
                const size_t                 vertexCount         = bLocal ? view._listGlobalVertex.size() : listVertex.size();
                const uint32*                pSource             = bLocal ? view._listLocalIndex.data() : mesh.getIndices().data() + input._firstIndex;
                const uint32                 sourceTriangleCount = indexCount / 3u;
                const size_t                 targetCount         = MathUtil::max( static_cast<size_t>( static_cast<float32>( sourceTriangleCount ) * rule._triangleRatio ), size_t{ 1 } ) * 3u;
                inoutRange._listIndex.resize( indexCount );
                // 언리얼 스켈레탈 메시 감소처럼 가까운 단계는 경계 · 이음매를 지키고 먼 단계는 풀어 준다(표가 단계마다 정한다). 법선을 오차에 넣어 이음매를 넘어도 음영이 덜 망가진다.
                const unsigned int simplifyFlags      = ( rule._bLockBorder ? meshopt_SimplifyLockBorder : 0u ) | ( rule._bPermissive ? meshopt_SimplifyPermissive : 0u ) |
                                                        ( rule._bPrune ? meshopt_SimplifyPrune : 0u );
                constexpr float32  arrNormalWeight[3] = { 0.5f, 0.5f, 0.5f };
                const size_t       kept               = meshopt_simplifyWithAttributes( inoutRange._listIndex.data(), pSource, indexCount, pPosition, vertexCount, vertexStride, pNormal, vertexStride, arrNormalWeight, 3,
                                                                                        nullptr, targetCount, maxError, simplifyFlags, &inoutRange._error );
                inoutRange._bReachedTarget            = kept <= targetCount ? SW_TRUE : SW_FALSE;
                inoutRange._listIndex.resize( kept );
            }

            /** @brief 단순화가 끝난 범위의 삼각형 순서를 정점 캐시에 맞추고 번호를 LOD 0 정점으로 되돌립니다. 다시 줄일 범위의 버릴 결과에는 하지 않게 단순화와 따로 둔다. */
            static void finishRange( const Mesh& mesh, const RangeInput& input, RangeResult& inoutRange )
            {
                if ( inoutRange._listIndex.empty() )
                    return;
                const RangeVertexView& view        = input._view;
                const bool             bLocal      = view._listGlobalVertex.empty() == false;
                const size_t           vertexCount = bLocal ? view._listGlobalVertex.size() : mesh.getCPUView().getVertices().size();
                // 단순화는 삼각형 순서를 정점 캐시에 맞추지 않는다. 다시 맞춘다(meshoptimizer 권장 순서, 임포터 `ModelImportGeometry` 와 같다). 번호를 차례대로 바꿔도 같은 순서를 낸다.
                meshopt_optimizeVertexCache( inoutRange._listIndex.data(), inoutRange._listIndex.data(), inoutRange._listIndex.size(), vertexCount );
                if ( bLocal == false )
                    return;
                for ( uint32& index : inoutRange._listIndex )
                {
                    index = view._listGlobalVertex[index];
                }
            }

            /**
             * @brief 단계 하나의 범위들을 맞출 오차입니다. 목표 삼각형 수에 닿은 범위들의 가장 큰 오차이고, 목표에 못 닿은 채 그보다 큰 오차까지 간 범위는 부르는 쪽이 이 오차로 다시 줄입니다.
             *        어느 범위도 목표에 닿지 않았으면 허용 오차가 단계 오차라 다시 줄일 범위가 없습니다(가장 큰 float).
             * @details 단계 오차는 구간 중 가장 큰 것이고 런타임이 그 값으로 단계를 고른다. 목표에 못 닿는 구간 하나(경계를 잠근 옷 조각)가 허용 오차 끝까지 가면
             *          삼각형은 거의 그대로인데 단계 전체가 훨씬 가까이에서만 그려진다(locomotion_2d 400 명이 모두 LOD 1 로 남아 스킨 변형 풀이 넘쳤다).
             *          Nanite · Godot 의 오차 기반 LOD 처럼 한 단계 안의 오차를 고르게 두고, 줄이기 어려운 구간이 삼각형을 더 남긴다.
             */
            static float32 computeReachedError( vector_reference<const RangeInput> listInput, vector_reference<const RangeResult> listRange )
            {
                bool    bAnyReached  = false;
                float32 reachedError = 0.0f;
                for ( size_t rangeIndex = 0; rangeIndex < listRange.size(); ++rangeIndex )
                {
                    const RangeResult& range = listRange[rangeIndex];
                    const bool         bKept = range._bDropped != SW_TRUE && listInput[rangeIndex]._indexCount != 0;
                    if ( bKept == false || range._bReachedTarget == SW_FALSE )
                        continue;
                    bAnyReached  = true;
                    reachedError = MathUtil::max( reachedError, range._error );
                }
                return bAnyReached ? reachedError : MathUtil::kMaxFloat;
            }
        };
    } // namespace

    bool CharacterLODSettings::populateLODs( Mesh& inoutMesh, const CharacterLODSettings& settings, const vector<CharacterLODSectionRule>& listRule )
    {
        using Internal = CharacterLODSettingsInternal;
        if ( settings._listLevel.empty() || inoutMesh.getIndexCount() == 0 )
            return true;
        const vector<MeshSection>&    listSection = inoutMesh.getSections();
        const vector<MeshVertex>&     listVertex  = inoutMesh.getCPUView().getVertices();
        const vector<MeshSkinVertex>& listSkin    = inoutMesh.getSkinVertices();
        vector<MeshLODLevel>          listLevel;
        vector<uint32>                listLevelIndex;
        vector<uint32>                listNewIndex;
        // 구간마다 따로 줄인다. 머티리얼 경계가 섞이지 않고 구간 범위가 그대로 이어 붙는다. 구간이 없으면 메시 전체가 범위 하나다.
        const size_t                 rangeCount = listSection.empty() ? 1u : listSection.size();
        vector<Internal::RangeInput> listInput( rangeCount );
        // 단계 오차를 메시 공간 거리로 싣는다(meshoptimizer.h `meshopt_simplifyScale` — 상대 오차 × 이 배율). 런타임이 화면 오차로 고른다(`MeshLODSubsystem`).
        const float32 errorScale    = meshopt_simplifyScale( &listVertex[0]._arrPosition[0], listVertex.size(), sizeof( MeshVertex ) );
        float32       previousError = 0.0f;
        for ( size_t rangeIndex = 0; rangeIndex < rangeCount; ++rangeIndex )
        {
            Internal::RangeInput& input = listInput[rangeIndex];
            input._firstIndex           = listSection.empty() ? 0u : listSection[rangeIndex]._firstIndex;
            input._indexCount           = listSection.empty() ? inoutMesh.getIndexCount() : listSection[rangeIndex]._indexCount;
        }
        // 구간마다 그 구간이 쓰는 정점만 단순화에 넘긴다(결과가 같은 부분 집합, `selectRangeVertices`). 메시 전체를 넘기면 구간마다 · 단계마다 전체 정점의 표를 만들고 훑는다.
        bool bPruneUsed = false;
        for ( const CharacterLODLevelRule& rule : settings._listLevel )
        {
            bPruneUsed = bPruneUsed || rule._bPrune;
        }
        Internal::PositionClasses classes;
        Internal::populatePositionClasses( listVertex, classes );
        EngineThreadAccess::parallelFor( span<Internal::RangeInput>( listInput ), ParallelSchedule::serialBelow( 2 ), [&inoutMesh, &classes, bPruneUsed]( uint32 /*rangeIndex*/, Internal::RangeInput& input )
        { Internal::selectRangeVertices( inoutMesh, classes, bPruneUsed, input ); } );
        const size_t                  levelCount = settings._listLevel.size();
        vector<Internal::RangeResult> listRange( levelCount * rangeCount ); // 단계 차례로 범위들을 잇는다
        for ( size_t levelIndex = 0; levelIndex < levelCount; ++levelIndex )
        {
            const CharacterLODLevelRule& rule = settings._listLevel[levelIndex];
            for ( size_t rangeIndex = 0; rangeIndex < rangeCount; ++rangeIndex )
            {
                Internal::RangeResult& range = listRange[levelIndex * rangeCount + rangeIndex];
                range._rule                  = rule;
                range._bDropped              = SW_FALSE;
                if ( listSection.empty() == false )
                {
                    const MeshSection&             section      = listSection[rangeIndex];
                    const CharacterLODSectionRule* pSectionRule = VectorUtil::findBy<&CharacterLODSectionRule::_section>( listRule, section._name );
                    range._bDropped                             = ( pSectionRule != nullptr && pSectionRule->_dropLevel > 0 && levelIndex + 1u >= pSectionRule->_dropLevel ) ? SW_TRUE : SW_FALSE;
                    if ( pSectionRule != nullptr )
                    {
                        range._rule._triangleRatio = MathUtil::min( rule._triangleRatio * pSectionRule->_detail, 1.0f );
                        range._rule._maxError      = rule._maxError / pSectionRule->_detail;
                    }
                }
            }
        }
        // 단계마다 LOD 0 에서 따로 줄이므로 단계 × 구간이 모두 독립이다(메시 · 입력은 읽기만 하고 제 결과 칸에만 쓴다). 단계마다 합류하면 가장 큰 구간(몸)을 단계 수만큼 차례로 기다린다.
        EngineThreadAccess::parallelFor( span<Internal::RangeResult>( listRange ), ParallelSchedule::serialBelow( 2 ), [&inoutMesh, &listInput, rangeCount]( uint32 resultIndex, Internal::RangeResult& range )
        { Internal::simplifyRange( inoutMesh, listInput[resultIndex % rangeCount], range._rule._maxError, range ); } );
        vector<float32> listReachedError( levelCount );
        for ( size_t levelIndex = 0; levelIndex < levelCount; ++levelIndex )
        {
            listReachedError[levelIndex] = Internal::computeReachedError( listInput, vector_reference<const Internal::RangeResult>( listRange.data() + levelIndex * rangeCount, rangeCount ) );
        }
        EngineThreadAccess::parallelFor( span<Internal::RangeResult>( listRange ), ParallelSchedule::serialBelow( 2 ),
                                         [&inoutMesh, &listInput, &listReachedError, rangeCount]( uint32 resultIndex, Internal::RangeResult& range )
        {
            const float32               reachedError = listReachedError[resultIndex / rangeCount];
            const Internal::RangeInput& input        = listInput[resultIndex % rangeCount];
            if ( range._bReachedTarget == SW_FALSE && range._error > reachedError )
                Internal::simplifyRange( inoutMesh, input, reachedError, range );
            Internal::finishRange( inoutMesh, input, range );
        } );
        for ( size_t levelIndex = 0; levelIndex < levelCount; ++levelIndex )
        {
            MeshLODLevel level{};
            float32      relativeError = 0.0f;
            listLevelIndex.clear();
            for ( const Internal::RangeResult& range : vector_reference<const Internal::RangeResult>( listRange.data() + levelIndex * rangeCount, rangeCount ) )
            {
                // 뺀 구간은 빈 범위다. 이 단계부터 그 구간을 그리지 않는다.
                if ( listSection.empty() == false )
                    level._listSectionRange.push_back( MeshLODSectionRange{ static_cast<uint32>( listLevelIndex.size() ), static_cast<uint32>( range._listIndex.size() ) } );
                listLevelIndex.insert( listLevelIndex.end(), range._listIndex.begin(), range._listIndex.end() );
                relativeError = MathUtil::max( relativeError, range._error );
            }
            // 단계마다 LOD 0 에서 따로 줄여 거친 단계의 오차가 작게 나올 수 있다. 앞 단계와의 최대로 단계 순서와 맞춘다(`Mesh::setLODs`).
            level._error  = MathUtil::max( relativeError * errorScale, previousError );
            previousError = level._error;
            if ( listLevelIndex.empty() || listLevelIndex.size() >= inoutMesh.getIndexCount() )
            {
                SW_LOG_ERROR_ID( "CharacterMeshLOD.LevelNotReduced", "Character LOD %# kept %# of %# indices - adjust triangle_ratio / max_error (engine/characters/character_lod.xml), the mesh keeps LOD 0 only",
                                 static_cast<uint32>( levelIndex ) + 1u, static_cast<uint32>( listLevelIndex.size() ), inoutMesh.getIndexCount() );
                return false;
            }
            // 이 단계가 쓰는 정점만 처음 쓰인 순서로 모은다 — 고른 단계 하나만 스키닝하므로 정점이 적을수록 싸다.
            listNewIndex.assign( listVertex.size(), constant::InvalidIndex::kUint32 );
            for ( uint32& index : listLevelIndex )
            {
                if ( listNewIndex[index] == constant::InvalidIndex::kUint32 )
                {
                    listNewIndex[index] = static_cast<uint32>( level._listVertex.size() );
                    level._listVertex.push_back( listVertex[index] );
                    if ( listSkin.empty() == false )
                        level._listSkinVertex.push_back( listSkin[index] );
                }
                index = listNewIndex[index];
            }
            level._listIndex = listLevelIndex;
            listLevel.push_back( std::move( level ) );
        }
        StringBuilder<constant::buffer::kMax256> summary;
        for ( const MeshLODLevel& level : listLevel )
        {
            summary.appendFormat( " %#/%# (error %#)", static_cast<uint32>( level._listIndex.size() / 3u ), static_cast<uint32>( level._listVertex.size() ), level._error );
        }
        if ( inoutMesh.setLODs( std::move( listLevel ) ) == false )
            return false; // setLODs 가 까닭을 남겼다
        // 단계마다 남은 삼각형 / 정점과 단계 오차(메시 공간) — 표(character_lod.xml)를 맞출 때 본다. 차림마다 한 번이다.
        SW_LOG_INFO_ID( "CharacterMeshLOD.LevelsBuilt", "Character LODs built from %# triangles / %# vertices:%#", inoutMesh.getIndexCount() / 3u, inoutMesh.getVertexCount(), summary.view() );
        return true;
    }

    /** @brief 캐릭터 LOD 표 데이터 파일 종류입니다(스키마 테스트와 카탈로그 편집기가 이 줄로 파일을 읽는다). */
    SW_ASSET_TYPE( CharacterLOD, AssetTypeDesc::makeDataFile( "characterlod", AssetTypeDesc::PathRule{ {}, {}, "/characters/character_lod.xml" }, AssetTypeLoader::of<CharacterLODSettings>() ) );
} // namespace sw
