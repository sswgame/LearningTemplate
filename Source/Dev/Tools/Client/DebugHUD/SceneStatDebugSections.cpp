/**
 * @file SceneStatDebugSections.cpp
 * @brief 디버그 HUD 의 씬 통계(`levels` · `components` · `renderstats`)와 대상 위에 글을 적는 `labels` 섹션입니다.
 */
#include "pch.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/FormatString.h"
#include "Core/String/fixed_string.h"
#include "Core/Time/Duration.h"

#include "Dev/Engine/System/Console/DebugHUDRegistrySubsystem.h"
#include "Dev/Engine/System/Console/DebugHUDSectionWriter.inl"
#include "Dev/Engine/System/Console/GameplayDebugTarget.h"
#include "Dev/Engine/World/Object/GameObject/ExternalObjectPoolRegistry.h"
#include "Dev/Engine/World/Scene/DevSceneIterationAccess.h"
#include "Dev/Engine/World/Scene/SceneLoadTimeRegistry.h"
#include "Dev/Tools/Client/DebugHUD/DebugSceneStatLines.h"
#include "Dev/Tools/Console/DebugHUDSectionLines.h"
#include "Dev/Tools/Console/DebugLevelMapData.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/DebugDraw/IDebugDrawQueue.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/RHI.h"
#include "Engine/Rendering/Renderer/Diagnostics/RenderDebugRegistrySubsystem.h"
#include "Engine/Rendering/Renderer/RHISubsystem.h"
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

            /** @brief 씬 구조가 바뀔 때만 다시 세는 값입니다(HUD 가 갱신마다 씬을 돌지 않게). */
            struct SceneCount
            {
                uint64                                 _structureGeneration{ 0 };
                uint32                                 _loadedLevelCount{ 0 }; ///< 다 선 레벨이 늘면 그 레벨의 오브젝트를 다시 센다
                vector<LevelCount>                     _listLevel;
                vector<DebugSceneStatLines::TypeCount> _listType;
            };

            static const SceneCount& countScene( const SceneIterationKey& key, const GameObjectManager& manager )
            {
                static thread_local SceneCount t_count{};
                const SceneSubLevelSubsystem&  subLevels  = manager.getSubsystem<SceneSubLevelSubsystem>();
                const uint64                   generation = manager.getStructureGeneration();
                vector<string>                 listLevelName;
                subLevels.collectSubLevelNames( listLevelName );
                const uint32 loadedCount = subLevels.getLoadedSubLevelCount();
                const bool   bSameLevels = t_count._listLevel.size() == listLevelName.size() && t_count._loadedLevelCount == loadedCount;
                if ( t_count._structureGeneration == generation && bSameLevels )
                    return t_count;

                t_count                      = SceneCount{};
                t_count._structureGeneration = generation;
                t_count._loadedLevelCount    = loadedCount;
                for ( const string& name : listLevelName )
                {
                    t_count._listLevel.push_back( LevelCount{ name, 0, 0 } );
                }
                manager.forEachGameObject( key, [&subLevels]( const GameObject* pObject )
                {
                    if ( pObject == nullptr )
                        return;
                    const uint32 componentCount = static_cast<uint32>( pObject->getComponentCount() );
                    for ( LevelCount& level : t_count._listLevel )
                    {
                        if ( subLevels.isObjectInSubLevel( level._name, pObject->getObjectID() ) == false )
                            continue;
                        ++level._objectCount;
                        level._componentCount += componentCount;
                    }
                    pObject->forEachComponent( []( const Component* pComponent )
                    { addType( t_count._listType, pComponent->getTypeInfo()->_name, pComponent->canEverTick() ); } );
                } );
                // 순회 차례는 실행마다 다르다 — 많은 것 먼저, 같으면 이름순으로 고정한다.
                VectorUtil::sort( t_count._listType, []( const DebugSceneStatLines::TypeCount& left, const DebugSceneStatLines::TypeCount& right )
                {
                    if ( left._count != right._count )
                        return left._count > right._count;
                    return string_view( left._name.c_str() ) < string_view( right._name.c_str() );
                } );
                return t_count;
            }

            static void addType( vector<DebugSceneStatLines::TypeCount>& listType, const hashed_string& name, bool bTicking )
            {
                const uint32 ticking = bTicking ? 1u : 0u;
                for ( DebugSceneStatLines::TypeCount& type : listType )
                {
                    if ( type._name == name )
                    {
                        ++type._count;
                        type._tickingCount += ticking;
                        return;
                    }
                }
                listType.push_back( DebugSceneStatLines::TypeCount{ name, 1, ticking } );
            }

            /** @brief 렌더러가 머티리얼을 넘어 배치를 묶는가입니다(`RenderPacketSceneCollector` 가 빌더에 주는 값). 장치가 없으면 아닙니다. */
            static bool isMergingAcrossMaterials()
            {
                const RHISubsystem* const pRHISubsystem = engine::EngineScopeUtil::findSubsystem<RHISubsystem>();
                const RHI* const          pRHI          = pRHISubsystem != nullptr ? pRHISubsystem->findRHI() : nullptr;
                return pRHI != nullptr && pRHI->hasDevice() && pRHI->getDevice().supportsNativeBindlessSampling();
            }

            static void writeLevels( DebugHUDSectionWriter& writer )
            {
                const GameObjectManager* const pManager = engine::ActiveSceneUtil::findActiveObjectManager();
                if ( pManager == nullptr )
                {
                    writer.addLine( "scene", "none" );
                    return;
                }
                const SceneCount&                       count     = countScene( writer.getSceneIterationKey(), *pManager );
                const SceneSubLevelSubsystem&           subLevels = pManager->getSubsystem<SceneSubLevelSubsystem>();
                const DebugSceneStatLines::ObjectCount& total     = DebugSceneStatLines::countObjects( writer.getSceneIterationKey(), *pManager );
                writer.addLineFormat( "objects", "%#", total._objectCount );
                writer.addLineFormat( "components", "%#", total._componentCount );
                writer.addLineFormat( "sublevels loaded", "%#", subLevels.getLoadedSubLevelCount() );
                writer.addLineFormat( "sublevels total", "%#", subLevels.getSubLevelCount() );
                // 영속 레벨은 어느 하위 레벨에도 들지 않은 것이다.
                uint32 persistentObjectCount    = total._objectCount;
                uint32 persistentComponentCount = total._componentCount;
                for ( const LevelCount& level : count._listLevel )
                {
                    persistentObjectCount -= level._objectCount;
                    persistentComponentCount -= level._componentCount;
                }
                writer.addLineFormat( "persistent objects", "%#", persistentObjectCount );
                writer.addLineFormat( "persistent components", "%#", persistentComponentCount );
                Scene* const             pScene             = engine::ActiveSceneUtil::findActiveScene();
                const optional<Duration> persistentDuration = pScene != nullptr ? SceneLoadTimeRegistry::findSceneLoadDuration( *pScene ) : nullopt;
                if ( persistentDuration.has_value() )
                    writer.addLineFormat( "persistent load ms", "%.1f", persistentDuration->toSeconds() * constant::time::kMillisecondsPerSecond );
                for ( const LevelCount& level : count._listLevel )
                {
                    SubLevelState state{};
                    if ( subLevels.tryGetSubLevelState( level._name, state ) == false )
                        continue;
                    const DebugHUDLineStyle style = state == SubLevelState::Failed ? DebugHUDLineStyle::Warning : DebugHUDLineStyle::Neutral;
                    writer.addLine( level._name, EnumNameCache::getEnumName( state ), style );
                    string label = level._name;
                    label += " objects";
                    writer.addLineFormat( label, "%#", level._objectCount );
                    label = level._name;
                    label += " components";
                    writer.addLineFormat( label, "%#", level._componentCount );
                    const optional<Duration> loadDuration = SceneLoadTimeRegistry::findSubLevelLoadDuration( subLevels, level._name );
                    if ( loadDuration.has_value() )
                    {
                        label = level._name;
                        label += " load ms";
                        writer.addLineFormat( label, "%.1f", loadDuration->toSeconds() * constant::time::kMillisecondsPerSecond );
                    }
                }
                if ( pScene == nullptr )
                    return;
                vector<string> listLevelName;
                for ( const LevelCount& level : count._listLevel )
                {
                    listLevelName.push_back( level._name );
                }
                DebugSceneStatLines::writeLevelCosts( writer, *pScene, listLevelName, isMergingAcrossMaterials() );
            }

            /** @brief 위에서 본 지도의 요약입니다 — 점 그림은 Debug Stats 창이 같은 자료(`DebugLevelMapData`)로 그립니다. */
            static void writeMap( DebugHUDSectionWriter& writer )
            {
                const GameObjectManager* const pManager = engine::ActiveSceneUtil::findActiveObjectManager();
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
                const GameObjectManager* const pManager = engine::ActiveSceneUtil::findActiveObjectManager();
                if ( pManager == nullptr )
                {
                    writer.addLine( "scene", "none" );
                    return;
                }
                const SceneCount& count = countScene( writer.getSceneIterationKey(), *pManager );
                writer.addLineFormat( "types", "%#", static_cast<uint32>( count._listType.size() ) );
                uint32 tickingCount = 0;
                for ( const DebugSceneStatLines::TypeCount& type : count._listType )
                {
                    tickingCount += type._tickingCount;
                }
                writer.addLineFormat( "ticking components", "%#", tickingCount );
                for ( size_t index = 0; index < writer.getShownCount( count._listType.size(), kMaxComponentTypes ); ++index )
                {
                    const DebugSceneStatLines::TypeCount& type = count._listType[index];
                    if ( type._tickingCount > 0 )
                        writer.addLineFormat( type._name.c_str(), "%# (%# ticking)", type._count, type._tickingCount );
                    else
                        writer.addLineFormat( type._name.c_str(), "%#", type._count );
                }
#if defined( SW_DO_CHECKS )
                // 풀 사용량은 쓰는 바이트가 큰 차례다
                vector<ObjectPoolUsage> listUsage;
                pManager->collectPoolUsage( listUsage );
                ExternalObjectPoolRegistry::appendPoolUsage( *pManager, listUsage );
                VectorUtil::sort( listUsage, []( const ObjectPoolUsage& left, const ObjectPoolUsage& right )
                {
                    if ( left._bytes != right._bytes )
                        return left._bytes > right._bytes;
                    return left._name < right._name;
                } );
                for ( size_t index = 0; index < writer.getShownCount( listUsage.size(), kMaxComponentTypes ); ++index )
                {
                    const ObjectPoolUsage&                  pool = listUsage[index];
                    fixed_string<constant::buffer::kMax256> label;
                    formatstring( label, "pool %#", pool._name.c_str() );
                    writer.addLineFormat( label.view(), "%# / %# used, %# KiB", pool._usedCount, pool._capacityCount, pool._bytes / constant::memory::kBytesPerKilobyte );
                }
#endif
            }

            static void writeTickCost( DebugHUDSectionWriter& writer )
            {
                const FrameProfilerSubsystem&                profiler = engine::EngineScopeUtil::getSubsystem<FrameProfilerSubsystem>();
                const GameObjectManager* const               pManager = engine::ActiveSceneUtil::findActiveObjectManager();
                const vector<DebugSceneStatLines::TypeCount> listNone;
                const bool                                   bCount = profiler.isEnabled() && pManager != nullptr;
                DebugSceneStatLines::writeTickCost( writer, profiler, bCount ? countScene( writer.getSceneIterationKey(), *pManager )._listType : listNone, kMaxTickTypes );
            }

            /** @brief 메시 · 머티리얼별 배치 합을 앞에서부터 `kMaxMeshes` 줄까지 `<@p pType> <이름>` 줄로 적습니다. */
            static void writeBatches( DebugHUDSectionWriter& writer, const utf8* pType, const vector<RenderBatchStats>& listBatch )
            {
                for ( size_t index = 0; index < writer.getShownCount( listBatch.size(), kMaxMeshes ); ++index )
                {
                    const RenderBatchStats&                 batch = listBatch[index];
                    fixed_string<constant::buffer::kMax256> label;
                    formatstring( label, "%# %#", pType, batch._name.c_str() );
                    writer.addLineFormat( label.view(), "%# tris in %# batches", batch._triangleCount, batch._batchCount );
                }
            }

            /** @brief 주 시점 씬 드로우의 패스별 합입니다. 처음 부른 뒤 몇 프레임은 비어 있다(렌더러가 원할 때만 센다). */
            static void writeRenderStats( DebugHUDSectionWriter& writer )
            {
                RenderDebugRegistrySubsystem* const pDebug = engine::EngineScopeUtil::findSubsystem<RenderDebugRegistrySubsystem>();
                if ( pDebug == nullptr )
                    return;
                pDebug->requestStats();
                const RenderFrameStats stats = pDebug->getStats();
                writer.addLineFormat( "passes", "%#", static_cast<uint32>( stats._listPass.size() ) );
                for ( size_t index = 0; index < writer.getShownCount( stats._listPass.size(), kMaxPasses ); ++index )
                {
                    const RenderFrameStats::PassStats& pass = stats._listPass[index];
                    writer.addLineFormat( pass._passName, "%# draws, %# tris", pass._drawCount, pass._triangleCount );
                }
                writeBatches( writer, "mesh", stats._listMesh );
                writeBatches( writer, "material", stats._listMaterial );
                // 묶음이 끊긴 까닭(0 인 까닭은 적지 않는다)
                for ( uint32 reason = 0; reason < static_cast<uint32>( DrawGroupBreak::Count ); ++reason )
                {
                    if ( stats._arrGroupBreak[reason] == 0 )
                        continue;
                    fixed_string<constant::buffer::kMax256> label;
                    formatstring( label, "break %#", EnumNameCache::getEnumName( static_cast<DrawGroupBreak>( reason ) ) );
                    writer.addLineFormat( label.view(), "%# draws", stats._arrGroupBreak[reason] );
                }
            }

            static void writeLabels( DebugHUDSectionWriter& writer )
            {
                const GameObjectManager* const pManager = engine::ActiveSceneUtil::findActiveObjectManager();
                const GameObject* const        pTarget  = pManager != nullptr ? GameplayDebugTarget::findTargetObject( *pManager ) : nullptr;
                if ( pTarget == nullptr )
                {
                    writer.addLine( "target", "none (debug.target, debug.pick, hud pick on)" );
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
                DebugHUDSectionLines::writeObjectWatches( *pManager, *pTarget, writer );
            }

            /** @brief 대상 위에 이름 · 컴포넌트 형식 · 컴포넌트의 감시 값을 띄웁니다. */
            static void drawLabels( const DebugHUDSectionDraw& draw )
            {
                const GameObjectManager&    manager = *draw._scene.getObjectManager(); // 부르는 쪽이 매니저가 있는 씬만 넘긴다(`DebugHUDSubsystem::drawSections`)
                const GameObject* const     pTarget = GameplayDebugTarget::findTargetObject( manager );
                const SceneComponent* const pRoot   = pTarget != nullptr ? pTarget->getPrimarySceneComponent() : nullptr;
                if ( pRoot == nullptr )
                    return;
                string text{ pTarget->getName().c_str() };
                pTarget->forEachComponent( [&text]( const Component* pComponent )
                {
                    text += "\n";
                    text += pComponent->getTypeInfo()->_name.c_str();
                } );
                DebugHUDSectionWriter writer{ DevSceneIterationAccess::getKey() };
                writer.showAllLines();
                DebugHUDSectionLines::writeObjectWatches( manager, *pTarget, writer );
                for ( uint32 index = 0; index < writer.getLineCount(); ++index )
                {
                    const DebugHUDSectionWriter::Line& line = writer.getLineAt( index );
                    text += "\n";
                    text += line._label;
                    text += ": ";
                    text += line._value;
                }
                const float3 position = pRoot->getWorldPosition() + float3( 0.0f, kLabelHeight, 0.0f );
                draw._queue.drawText( position, text, float4( 1.0f, 1.0f, kLabelBlue, 1.0f ), Duration::zero(), {} );
            }
        };
    } // namespace

    SW_DEBUG_HUD_SECTION( levels, "levels", "Levels and sublevels", SceneStatDebugSectionsInternal::kLevelSectionOrder, DebugHUDSectionFlag::None, &SceneStatDebugSectionsInternal::writeLevels );
    SW_DEBUG_HUD_SECTION( components, "components", "Component types", SceneStatDebugSectionsInternal::kComponentSectionOrder, DebugHUDSectionFlag::None, &SceneStatDebugSectionsInternal::writeComponents );
    SW_DEBUG_HUD_SECTION( map, "map", "Level map", SceneStatDebugSectionsInternal::kMapSectionOrder, DebugHUDSectionFlag::None, &SceneStatDebugSectionsInternal::writeMap );
    SW_DEBUG_HUD_SECTION( tickcost, "tickcost", "Spawn and tick cost", SceneStatDebugSectionsInternal::kTickCostSectionOrder, DebugHUDSectionFlag::UsesFrameProfiler, &SceneStatDebugSectionsInternal::writeTickCost );
    SW_DEBUG_HUD_CATEGORY( labels, "labels", "Debug target labels (world text)", SceneStatDebugSectionsInternal::kLabelSectionOrder, DebugHUDSectionFlag::None, &SceneStatDebugSectionsInternal::writeLabels,
                           &SceneStatDebugSectionsInternal::drawLabels, nullptr );
    // 패스별 합 뒤에 감시 값 묶음이 붙는다(묶음에 값이 늘면 섹션에도 는다)
    SW_DEBUG_HUD_CATEGORY( renderstats, "renderstats", "Renderer counters", SceneStatDebugSectionsInternal::kRenderSectionOrder, DebugHUDSectionFlag::None, &SceneStatDebugSectionsInternal::writeRenderStats, nullptr, "Render" );
} // namespace sw
