/**
 * @file SceneSystemDebugSections.cpp
 * @brief 디버그 HUD 섹션 `characters`(스켈레탈 메시를 중요도 · LOD · 애니메이션 · 래그돌 · 스키닝별로)와 `world`(광원 · 그림자, 방출기, 내비 에이전트, 네트워크 대역 · 복제)입니다.
 * @details 물리 깨움 · 잠듦은 `physics` 구역, 소리 보이스는 `audio` 구역에 있습니다. 언리얼 `stat anim` · `stat particles` · `stat net`, 유니티 Profiler 의 모듈 탭 자리입니다.
 */
#include "pch.h"

#include "Core/Container/string.h"
#include "Core/String/FormatString.h"
#include "Core/String/fixed_string.h"

#include "Dev/Engine/System/Console/DebugHUDCountTable.h"
#include "Dev/Engine/System/Console/DebugHUDRegistrySubsystem.h"
#include "Dev/Engine/System/Console/DebugHUDSectionWriter.inl"
#include "Dev/Tools/Client/DebugHUD/DebugSceneStatLines.h"

#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Network/Session/NetSessionSubsystem.h"
#include "Engine/Rendering/Renderer/Diagnostics/RenderDebugRegistrySubsystem.h"
#include "Engine/World/Character/Hit/RagdollComponent.h"
#include "Engine/World/Navigation/Component/NavMeshAgentComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Scene/SceneSubsystem.h"
#include "Engine/World/Significance/Component/SignificanceComponent.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct SceneSystemDebugSectionsInternal
        {
            static constexpr int32 kCharacterSectionOrder = 47;
            static constexpr int32 kWorldSectionOrder     = 48;

            static void writeCharacters( DebugHUDSectionWriter& writer )
            {
                const GameObjectManager* const pManager = engine::ActiveSceneUtil::findActiveObjectManager();
                if ( pManager == nullptr )
                {
                    writer.addLine( "scene", "none" );
                    return;
                }
                DebugHUDCountTable tableTier;
                DebugHUDCountTable tableLOD;
                DebugHUDCountTable tablePose;
                DebugHUDCountTable tableSkinning;
                DebugHUDCountTable tableRagdoll;
                uint32             meshCount = 0;
                pManager->forEachComponentOfType<SkeletalMeshComponent>( writer.getSceneIterationKey(), [&]( const SkeletalMeshComponent* pMesh )
                {
                    ++meshCount;
                    const SignificanceComponent* const      pSignificance = pMesh->getOwner().getComponent<SignificanceComponent>();
                    fixed_string<constant::buffer::kMax128> key;
                    if ( pSignificance != nullptr )
                        formatstring( key, "%#", pSignificance->getTier() );
                    tableTier.add( pSignificance != nullptr ? key.view() : string_view( "none" ) );
                    formatstring( key, "%#", pMesh->getLODIndex() );
                    tableLOD.add( key.view() );
                    tablePose.add( pMesh->isPoseNeededThisFrame() ? "updated" : "skipped" );
                    tableSkinning.add( pMesh->findSkinSourceMesh() != nullptr ? "skinned" : "unskinned" );
                } );
                pManager->forEachComponentOfType<RagdollComponent>( writer.getSceneIterationKey(), [&tableRagdoll]( const RagdollComponent* pRagdoll )
                { tableRagdoll.add( EnumNameCache::getEnumName( pRagdoll->getState() ) ); } );
                writer.addLineFormat( "skeletal meshes", "%#", meshCount );
                tableTier.write( writer, "tier" );
                tableLOD.write( writer, "lod" );
                tablePose.write( writer, "pose" );
                tableSkinning.write( writer, "mesh" );
                tableRagdoll.write( writer, "ragdoll" );
            }

            static void writeLights( DebugHUDSectionWriter& writer, const GameObjectManager& manager )
            {
                RenderDebugRegistrySubsystem* const pDebug = engine::EngineScopeUtil::findSubsystem<RenderDebugRegistrySubsystem>();
                if ( pDebug == nullptr )
                {
                    DebugSceneStatLines::writeLights( writer, manager, nullptr );
                    return;
                }
                pDebug->requestStats();
                const RenderFrameStats stats = pDebug->getStats();
                DebugSceneStatLines::writeLights( writer, manager, &stats );
            }

            static void writeNetwork( DebugHUDSectionWriter& writer )
            {
                NetSessionSubsystem* const pSession = engine::EngineScopeUtil::findSubsystem<NetSessionSubsystem>();
                if ( pSession == nullptr || pSession->getRole() == NetSessionRole::None )
                {
                    DebugSceneStatLines::writeNetwork( writer, nullptr );
                    return;
                }
                const NetStatsReport report = pSession->makeStatsReport();
                DebugSceneStatLines::writeNetwork( writer, &report );
            }

            static void writeWorld( DebugHUDSectionWriter& writer )
            {
                const GameObjectManager* const pManager = engine::ActiveSceneUtil::findActiveObjectManager();
                if ( pManager == nullptr )
                {
                    writer.addLine( "scene", "none" );
                    return;
                }
                writeLights( writer, *pManager );
                DebugSceneStatLines::writeParticles( writer, *pManager );
                writer.addLineFormat( "nav agents", "%#", static_cast<uint32>( pManager->getComponentRegistry().getAll<NavMeshAgentComponent>().size() ) );
                writeNetwork( writer );
            }
        };
    } // namespace

    SW_DEBUG_HUD_SECTION( characters, "characters", "Characters by significance, LOD, animation", SceneSystemDebugSectionsInternal::kCharacterSectionOrder, DebugHUDSectionFlag::None,
                          &SceneSystemDebugSectionsInternal::writeCharacters );
    SW_DEBUG_HUD_SECTION( world, "world", "Lights, particles, navigation, network", SceneSystemDebugSectionsInternal::kWorldSectionOrder, DebugHUDSectionFlag::None,
                          &SceneSystemDebugSectionsInternal::writeWorld );
} // namespace sw
