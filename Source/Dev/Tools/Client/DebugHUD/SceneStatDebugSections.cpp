/**
 * @file SceneStatDebugSections.cpp
 * @brief 디버그 HUD 의 씬 통계(`levels` · `components` · `renderstats`)와 대상 위에 글을 적는 `labels` 섹션입니다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Dev/Engine/System/Console/DebugHUDRegistrySubsystem.h"
#include "Dev/Engine/System/Console/DebugHUDSectionFormat.h"
#include "Dev/Engine/System/Console/GameplayDebugTarget.h"
#include "Dev/Engine/World/Object/GameObject/Serialization/SceneValidationIssuesSubsystem.h"
#include "Dev/Tools/Console/DebugLevelMapData.h"

#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/DebugDraw/IDebugDrawQueue.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Renderer/Debug/RenderDebugRegistrySubsystem.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/Component/SceneComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Scene/SceneSubLevelSubsystem.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Foundation/Reflection/EnumNameCache.h"
#include "Foundation/Reflection/ReflectionValidation.h"
#include "Foundation/Reflection/TypeInfo.h"

namespace sw
{
    namespace
    {
        struct SceneStatDebugSectionsInternal
        {
            static constexpr int32   kLevelSectionOrder     = 41;
            static constexpr int32   kComponentSectionOrder = 42;
            static constexpr int32   kRenderSectionOrder    = 43;
            static constexpr int32   kLabelSectionOrder     = 225;
            static constexpr size_t  kMaxComponentTypes     = 12;
            static constexpr int32   kMapSectionOrder       = 46;
            static constexpr size_t  kMaxPasses             = 12;
            static constexpr size_t  kMaxMeshes             = 8;
            static constexpr int32   kTickCostSectionOrder  = 44;
            static constexpr size_t  kMaxTickTypes          = 12;
            static constexpr float32 kLabelHeight           = 2.0f; ///< 대상 자리 위(m)에 글을 띄운다
            static constexpr float32 kLabelBlue             = 0.3f; ///< 노란 글자의 파랑 성분

            struct LevelCount
            {
                string _name;
                uint32 _objectCount{ 0 };
                uint32 _componentCount{ 0 };
            };

            struct TypeCount
            {
                hashed_string _name;
                uint32        _count{ 0 };
            };

            /** @brief 씬 구조가 바뀔 때만 다시 세는 값입니다(HUD 가 갱신마다 씬을 돌지 않게). */
            struct SceneCount
            {
                uint64             _structureGeneration{ 0 };
                uint32             _objectCount{ 0 };
                uint32             _componentCount{ 0 };
                uint32             _loadedLevelCount{ 0 }; ///< 다 선 레벨이 늘면 그 레벨의 오브젝트를 다시 센다
                vector<LevelCount> _listLevel;
                vector<TypeCount>  _listType;
            };

            static const SceneCount& countScene( const SceneIterationKey& key, const GameObjectManager& manager )
            {
                static thread_local SceneCount s_count{};
                const SceneSubLevelSubsystem&  subLevels  = manager.getSubsystem<SceneSubLevelSubsystem>();
                const uint64                   generation = manager.getStructureGeneration();
                vector<string>                 listLevelName;
                subLevels.collectSubLevelNames( listLevelName );
                const uint32 loadedCount = subLevels.getLoadedSubLevelCount();
                const bool   bSameLevels = s_count._listLevel.size() == listLevelName.size() && s_count._loadedLevelCount == loadedCount;
                if ( s_count._structureGeneration == generation && bSameLevels )
                    return s_count;

                s_count                      = SceneCount{};
                s_count._structureGeneration = generation;
                s_count._loadedLevelCount    = loadedCount;
                for ( const string& name : listLevelName )
                {
                    s_count._listLevel.push_back( LevelCount{ name, 0, 0 } );
                }
                manager.forEachGameObject( key, [&subLevels]( const GameObject* pObject )
                {
                    if ( pObject == nullptr )
                        return;
                    const uint32 componentCount = static_cast<uint32>( pObject->getComponentCount() );
                    ++s_count._objectCount;
                    s_count._componentCount += componentCount;
                    for ( LevelCount& level : s_count._listLevel )
                    {
                        if ( subLevels.isObjectInSubLevel( level._name, pObject->getObjectID() ) == false )
                            continue;
                        ++level._objectCount;
                        level._componentCount += componentCount;
                    }
                    pObject->forEachComponent( []( const Component* pComponent )
                    { addType( s_count._listType, pComponent->getTypeInfo()->_name ); } );
                } );
                // 순회 차례는 실행마다 다르다 — 많은 것 먼저, 같으면 이름순으로 고정한다.
                VectorUtil::sort( s_count._listType, []( const TypeCount& left, const TypeCount& right )
                {
                    if ( left._count != right._count )
                        return left._count > right._count;
                    return string_view( left._name.c_str() ) < string_view( right._name.c_str() );
                } );
                return s_count;
            }

            static void addType( vector<TypeCount>& listType, const hashed_string& name )
            {
                for ( TypeCount& type : listType )
                {
                    if ( type._name == name )
                    {
                        ++type._count;
                        return;
                    }
                }
                listType.push_back( TypeCount{ name, 1 } );
            }

            /** @brief 레벨 하나가 그리는 몫입니다(컬링 전 상한). */
            struct LevelCost
            {
                string              _name;
                vector<const Mesh*> _listMesh; ///< 겹치지 않는 메시(메모리를 한 번만 센다)
                uint64              _triangleCount{ 0 };
                uint64              _meshBytes{ 0 };
                uint32              _meshComponentCount{ 0 };
                uint32              _errorCount{ 0 };
            };

            /** @brief @p objectID 가 든 하위 레벨의 번호입니다. 어느 하위 레벨도 아니면 0(영속 레벨)입니다. */
            static size_t findLevelIndex( const SceneSubLevelSubsystem& subLevels, const vector<LevelCost>& listCost, uint64 objectID )
            {
                for ( size_t index = 1; index < listCost.size(); ++index )
                {
                    if ( subLevels.isObjectInSubLevel( listCost[index]._name, objectID ) )
                        return index;
                }
                return 0;
            }

            /**
             * @brief 레벨마다 메시 컴포넌트 · 삼각형(LOD 0, 컬링 전) · 메시 메모리(CPU 정점 + 인덱스) · 검증 오류를 적습니다.
             * @details 메시는 늦게 도착해 씬 구조 판으로 캐시하지 않고 갱신(4 Hz)마다 센다.
             */
            static void writeLevelCosts( DebugHUDSectionWriter& writer, const GameObjectManager& manager, const SceneCount& count )
            {
                const SceneSubLevelSubsystem& subLevels = manager.getSubsystem<SceneSubLevelSubsystem>();
                vector<LevelCost>             listCost;
                listCost.push_back( { "persistent", {}, 0, 0, 0, 0 } );
                for ( const LevelCount& level : count._listLevel )
                {
                    listCost.push_back( { level._name, {}, 0, 0, 0, 0 } );
                }
                manager.forEachComponentOfType<MeshComponent>( writer.getSceneIterationKey(), [&subLevels, &listCost]( const MeshComponent* pComponent )
                {
                    const Mesh* const pMesh = pComponent->getRawMesh();
                    if ( pMesh == nullptr )
                        return;
                    LevelCost& cost = listCost[findLevelIndex( subLevels, listCost, pComponent->getOwner().getObjectID() )];
                    ++cost._meshComponentCount;
                    cost._triangleCount += pMesh->getIndexCount() / 3u;
                    if ( VectorUtil::contains( cost._listMesh, pMesh ) )
                        return;
                    cost._listMesh.push_back( pMesh );
                    cost._meshBytes += pMesh->getCPUVertexBytes() + static_cast<uint64>( pMesh->getDrawIndexCount() ) * sizeof( uint32 );
                } );
                const SceneValidationIssuesSubsystem* const pIssues = manager.getSceneScope().find<SceneValidationIssuesSubsystem>();
                if ( pIssues != nullptr )
                {
                    vector<ValidationIssue> listIssue;
                    pIssues->collectIssues( listIssue );
                    for ( const ValidationIssue& issue : listIssue )
                    {
                        if ( issue._severity == LogLevel::Error )
                            ++listCost[findLevelIndex( subLevels, listCost, issue._sourceID )]._errorCount;
                    }
                }
                for ( const LevelCost& cost : listCost )
                {
                    string label = cost._name;
                    label += " mesh components";
                    writer.addLineFormat( label, "%#", cost._meshComponentCount );
                    label = cost._name;
                    label += " triangles";
                    writer.addLineFormat( label, "%#", cost._triangleCount );
                    label = cost._name;
                    label += " mesh KiB";
                    writer.addLineFormat( label, "%#", cost._meshBytes / constant::memory::kBytesPerKilobyte );
                    label = cost._name;
                    label += " validation errors";
                    writer.addLineFormat( label, "%#", cost._errorCount );
                }
            }

            static void writeLevels( DebugHUDSectionWriter& writer )
            {
                const GameObjectManager* const pManager = engine::findActiveObjectManager();
                if ( pManager == nullptr )
                {
                    writer.addLine( "scene", "none" );
                    return;
                }
                const SceneCount&             count     = countScene( writer.getSceneIterationKey(), *pManager );
                const SceneSubLevelSubsystem& subLevels = pManager->getSubsystem<SceneSubLevelSubsystem>();
                writer.addLineFormat( "objects", "%#", count._objectCount );
                writer.addLineFormat( "components", "%#", count._componentCount );
                writer.addLineFormat( "sublevels loaded", "%#", subLevels.getLoadedSubLevelCount() );
                writer.addLineFormat( "sublevels total", "%#", subLevels.getSubLevelCount() );
                for ( const LevelCount& level : count._listLevel )
                {
                    SubLevelState state{};
                    if ( subLevels.findSubLevelState( level._name, state ) == false )
                        continue;
                    const DebugHUDLineStyle style = state == SubLevelState::Failed ? DebugHUDLineStyle::Warning : DebugHUDLineStyle::Neutral;
                    writer.addLine( level._name, getEnumName( state ), style );
                    string label = level._name;
                    label += " objects";
                    writer.addLineFormat( label, "%#", level._objectCount );
                    label = level._name;
                    label += " components";
                    writer.addLineFormat( label, "%#", level._componentCount );
#if defined( SW_DO_CHECKS )
                    const optional<Duration> loadDuration = subLevels.findSubLevelLoadDuration( level._name );
                    if ( loadDuration.has_value() )
                    {
                        label = level._name;
                        label += " load ms";
                        writer.addLineFormat( label, "%.1f", loadDuration->toSeconds() * constant::time::kMillisecondsPerSecond );
                    }
#endif
                }
                writeLevelCosts( writer, *pManager, count );
            }

            /** @brief 위에서 본 지도의 요약입니다 — 점 그림은 Debug Stats 창이 같은 자료(`DebugLevelMapData`)로 그립니다. */
            static void writeMap( DebugHUDSectionWriter& writer )
            {
                const GameObjectManager* const pManager = engine::findActiveObjectManager();
                if ( pManager == nullptr )
                {
                    writer.addLine( "scene", "none" );
                    return;
                }
                DebugLevelMapData data;
                data.collect( writer.getSceneIterationKey(), *pManager );
                writer.addLineFormat( "objects", "%#", static_cast<uint32>( data._listPoint.size() ) );
                for ( uint32 level = 0; level < static_cast<uint32>( data._listLevelName.size() ); ++level )
                {
                    const DebugLevelMapBounds bounds = DebugLevelMapBounds::compute( data._listPoint, level );
                    if ( bounds._bEmpty )
                        continue;
                    string label = data._listLevelName[level];
                    label += " area";
                    writer.addLineFormat( label, "x %.1f..%.1f z %.1f..%.1f", bounds._min._x, bounds._max._x, bounds._min._y, bounds._max._y );
                }
            }

            static void writeComponents( DebugHUDSectionWriter& writer )
            {
                const GameObjectManager* const pManager = engine::findActiveObjectManager();
                if ( pManager == nullptr )
                {
                    writer.addLine( "scene", "none" );
                    return;
                }
                const SceneCount& count = countScene( writer.getSceneIterationKey(), *pManager );
                writer.addLineFormat( "types", "%#", static_cast<uint32>( count._listType.size() ) );
                for ( size_t index = 0; index < count._listType.size() && index < kMaxComponentTypes; ++index )
                {
                    writer.addLineFormat( count._listType[index]._name.c_str(), "%#", count._listType[index]._count );
                }
#if defined( SW_DO_CHECKS )
                // 풀 사용량은 쓰는 바이트가 큰 차례다
                vector<ObjectPoolUsage> listUsage;
                pManager->collectPoolUsage( listUsage );
                VectorUtil::sort( listUsage, []( const ObjectPoolUsage& left, const ObjectPoolUsage& right )
                {
                    if ( left._bytes != right._bytes )
                        return left._bytes > right._bytes;
                    return left._name < right._name;
                } );
                for ( size_t index = 0; index < listUsage.size() && index < kMaxComponentTypes; ++index )
                {
                    const ObjectPoolUsage&                  pool = listUsage[index];
                    fixed_string<constant::buffer::kMax256> label;
                    formatTruncated( label, "pool %#", pool._name.c_str() );
                    writer.addLineFormat( label.view(), "%# / %# used, %# KiB", pool._usedCount, pool._capacityCount, pool._bytes / constant::memory::kBytesPerKilobyte );
                }
#endif
            }

            /** @brief 이름이 @p name 인 프로파일러 구간의 번호입니다. */
            static optional<uint32> findScope( const FrameProfilerSubsystem& profiler, string_view name )
            {
                const uint32 count = profiler.getScopeCount();
                for ( uint32 slot = 0; slot < count; ++slot )
                {
                    const utf8* const pName = profiler.findScopeName( slot );
                    if ( pName != nullptr && name == string_view( pName ) )
                        return slot;
                }
                return nullopt;
            }

            struct TickCost
            {
                hashed_string _name;
                uint64        _nanos{ 0 };
                uint32        _count{ 0 };
            };

            /** @brief 직전 프레임의 생성 · 파괴 수와 일괄 틱 시간이 긴 타입입니다. 가상 틱 타입은 구간이 없어 나오지 않습니다. */
            static void writeTickCost( DebugHUDSectionWriter& writer )
            {
                if ( engine::getSubsystem<FrameProfilerSubsystem>().isEnabled() == false )
                {
                    writer.addLine( "profiler", "off (profile.trace on)" );
                    return;
                }
                writer.addLineFormat( "spawned last frame", "%#", findLastFrameCount( "Scene.ObjectsSpawned" ) );
                writer.addLineFormat( "destroyed last frame", "%#", findLastFrameCount( "Scene.ObjectsDestroyed" ) );
                const GameObjectManager* const pManager = engine::findActiveObjectManager();
                if ( pManager == nullptr )
                    return;
                vector<TickCost> listCost;
                for ( const TypeCount& type : countScene( writer.getSceneIterationKey(), *pManager )._listType )
                {
                    // 구간 이름은 생성 코드가 적는다(`CodeGenerator.cpp` 의 `kTickBatchScopeName_`).
                    fixed_string<constant::buffer::kMax256> scopeName;
                    formatstring( scopeName, "GT.Scene.tickBatch.%#", type._name.c_str() );
                    const uint64 nanos = findLastFrameNanos( scopeName.view() );
                    if ( nanos > 0 )
                        listCost.push_back( TickCost{ type._name, nanos, type._count } );
                }
                VectorUtil::sort( listCost, []( const TickCost& left, const TickCost& right )
                {
                    if ( left._nanos != right._nanos )
                        return left._nanos > right._nanos;
                    return string_view( left._name.c_str() ) < string_view( right._name.c_str() );
                } );
                for ( size_t index = 0; index < listCost.size() && index < kMaxTickTypes; ++index )
                {
                    const TickCost&                         cost = listCost[index];
                    fixed_string<constant::buffer::kMax256> label;
                    formatstring( label, "tick %#", cost._name.c_str() );
                    writer.addLineFormat( label.view(), "%.3f ms (%#)", static_cast<float64>( cost._nanos ) / constant::time::kNanosecondsPerMillisecond, cost._count );
                }
            }

            static uint64 findLastFrameCount( string_view name )
            {
                const FrameProfilerSubsystem& profiler = engine::getSubsystem<FrameProfilerSubsystem>();
                const optional<uint32>        slot     = findScope( profiler, name );
                return slot.has_value() ? profiler.getLastFrameCount( *slot ) : 0;
            }

            static uint64 findLastFrameNanos( string_view name )
            {
                const FrameProfilerSubsystem& profiler = engine::getSubsystem<FrameProfilerSubsystem>();
                const optional<uint32>        slot     = findScope( profiler, name );
                return slot.has_value() ? profiler.getLastFrameNanos( *slot ) : 0;
            }

            /** @brief 주 시점 씬 드로우의 패스별 합입니다. 처음 부른 뒤 몇 프레임은 비어 있다(렌더러가 원할 때만 센다). */
            static void writeRenderStats( DebugHUDSectionWriter& writer )
            {
                RenderDebugRegistrySubsystem* const pDebug = engine::findSubsystem<RenderDebugRegistrySubsystem>();
                if ( pDebug == nullptr )
                    return;
                pDebug->requestStats();
                const RenderFrameStats stats = pDebug->getStats();
                writer.addLineFormat( "passes", "%#", static_cast<uint32>( stats._listPass.size() ) );
                for ( size_t index = 0; index < stats._listPass.size() && index < kMaxPasses; ++index )
                {
                    const RenderPassStats& pass = stats._listPass[index];
                    writer.addLineFormat( pass._passName, "%# draws, %# tris", pass._drawCount, pass._triangleCount );
                }
                for ( size_t index = 0; index < stats._listMesh.size() && index < kMaxMeshes; ++index )
                {
                    const RenderBatchStats&                 mesh = stats._listMesh[index];
                    fixed_string<constant::buffer::kMax256> label;
                    formatTruncated( label, "mesh %#", mesh._name.c_str() );
                    writer.addLineFormat( label.view(), "%# tris in %# batches", mesh._triangleCount, mesh._batchCount );
                }
                for ( size_t index = 0; index < stats._listMaterial.size() && index < kMaxMeshes; ++index )
                {
                    const RenderBatchStats&                 material = stats._listMaterial[index];
                    fixed_string<constant::buffer::kMax256> label;
                    formatTruncated( label, "material %#", material._name.c_str() );
                    writer.addLineFormat( label.view(), "%# tris in %# batches", material._triangleCount, material._batchCount );
                }
                // 묶음이 끊긴 까닭(0 인 까닭은 적지 않는다)
                for ( uint32 reason = 0; reason < static_cast<uint32>( DrawGroupBreak::Count ); ++reason )
                {
                    if ( stats._arrGroupBreak[reason] == 0 )
                        continue;
                    fixed_string<constant::buffer::kMax256> label;
                    formatstring( label, "break %#", getEnumName( static_cast<DrawGroupBreak>( reason ) ) );
                    writer.addLineFormat( label.view(), "%# draws", stats._arrGroupBreak[reason] );
                }
            }

            static const GameObject* findTarget()
            {
                const GameObjectManager* const pManager = engine::findActiveObjectManager();
                return pManager != nullptr ? GameplayDebugTarget::findTargetObject( *pManager ) : nullptr;
            }

            static void writeLabels( DebugHUDSectionWriter& writer )
            {
                const GameObject* const pTarget = findTarget();
                if ( pTarget == nullptr )
                {
                    writer.addLine( "target", "none (debug.target, debug.pick)" );
                    return;
                }
                writer.addLine( "target", pTarget->getName().c_str() );
                writer.addLineFormat( "id", "%#", pTarget->getObjectID() );
                const SceneComponent* const pRoot = pTarget->getPrimarySceneComponent();
                if ( pRoot != nullptr )
                {
                    const float3 position = pRoot->getWorldPosition();
                    writer.addLineFormat( "position", "%.2f %.2f %.2f", position._x, position._y, position._z );
                }
            }

            static void drawLabels( const DebugHUDSectionDraw& draw )
            {
                const GameObject* const     pTarget = findTarget();
                const SceneComponent* const pRoot   = pTarget != nullptr ? pTarget->getPrimarySceneComponent() : nullptr;
                if ( pRoot == nullptr )
                    return;
                string text{ pTarget->getName().c_str() };
                pTarget->forEachComponent( [&text]( const Component* pComponent )
                {
                    text += "\n";
                    text += pComponent->getTypeInfo()->_name.c_str();
                } );
                const float3 position = pRoot->getWorldPosition() + float3( 0.0f, kLabelHeight, 0.0f );
                draw._queue.drawText( position, text, float4( 1.0f, 1.0f, kLabelBlue, 1.0f ) );
            }
        };
    } // namespace

    SW_DEBUG_HUD_SECTION( levels, "levels", "Levels and sublevels", SceneStatDebugSectionsInternal::kLevelSectionOrder, DebugHUDSectionFlag::kNone, &SceneStatDebugSectionsInternal::writeLevels );
    SW_DEBUG_HUD_SECTION( components, "components", "Component types", SceneStatDebugSectionsInternal::kComponentSectionOrder, DebugHUDSectionFlag::kNone, &SceneStatDebugSectionsInternal::writeComponents );
    SW_DEBUG_HUD_SECTION( map, "map", "Level map", SceneStatDebugSectionsInternal::kMapSectionOrder, DebugHUDSectionFlag::kNone, &SceneStatDebugSectionsInternal::writeMap );
    SW_DEBUG_HUD_SECTION( tickcost, "tickcost", "Spawn and tick cost", SceneStatDebugSectionsInternal::kTickCostSectionOrder, DebugHUDSectionFlag::kUsesFrameProfiler, &SceneStatDebugSectionsInternal::writeTickCost );
    SW_DEBUG_HUD_CATEGORY( labels, "labels", "Debug target labels (world text)", SceneStatDebugSectionsInternal::kLabelSectionOrder, DebugHUDSectionFlag::kNone, &SceneStatDebugSectionsInternal::writeLabels,
                           &SceneStatDebugSectionsInternal::drawLabels, nullptr );
    // 패스별 합 뒤에 감시 값 묶음이 붙는다(묶음에 값이 늘면 섹션에도 는다)
    SW_DEBUG_HUD_CATEGORY( renderstats, "renderstats", "Renderer counters", SceneStatDebugSectionsInternal::kRenderSectionOrder, DebugHUDSectionFlag::kNone, &SceneStatDebugSectionsInternal::writeRenderStats, nullptr, "Render" );
} // namespace sw
