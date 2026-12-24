/**
 * @file SceneSystemDebugSections.cpp
 * @brief 디버그 HUD 섹션 `characters`(스켈레탈 메시를 중요도 · LOD · 애니메이션 · 래그돌 · 스키닝별로)와 `world`(광원 · 그림자, 방출기, 내비 에이전트, 네트워크 대역 · 복제)입니다.
 * @details 물리 깨움 · 잠듦은 `physics` 구역, 소리 보이스는 `audio` 구역에 있습니다. 언리얼 `stat anim` · `stat particles` · `stat net`, 유니티 Profiler 의 모듈 탭 자리입니다.
 */
#include "pch.h"

#include "Core/Container/string.h"
#include "Core/String/fixed_string.h"
#include "Core/String/formatString.h"

#include "Dev/Engine/System/Console/DebugHUDCountTable.h"
#include "Dev/Engine/System/Console/DebugHUDRegistrySubsystem.h"
#include "Dev/Engine/System/Console/DebugHUDSectionFormat.h"

#include "Engine/Animation/Component/SkeletalMeshComponent.h"
#include "Engine/Base/EngineSubsystems.h"
#include "Engine/Net/Network/NetSessionSubsystem.h"
#include "Engine/Rendering/Renderer/Debug/RenderDebugRegistrySubsystem.h"
#include "Engine/Rendering/VFX/VFXComponent.h"
#include "Engine/Rendering/Visual/Component/LightComponent.h"
#include "Engine/World/Character/Hit/RagdollComponent.h"
#include "Engine/World/Navigation/Scene/SceneNavigationSubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.inl"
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
                const GameObjectManager* const pManager = engine::findActiveObjectManager();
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
                    tableSkinning.add( pMesh->getSkinSourceMesh() != nullptr ? "skinned" : "unskinned" );
                } );
                pManager->forEachComponentOfType<RagdollComponent>( writer.getSceneIterationKey(), [&tableRagdoll]( const RagdollComponent* pRagdoll )
                { tableRagdoll.add( getEnumName( pRagdoll->getState() ) ); } );
                writer.addLineFormat( "skeletal meshes", "%#", meshCount );
                tableTier.write( writer, "tier" );
                tableLOD.write( writer, "lod" );
                tablePose.write( writer, "pose" );
                tableSkinning.write( writer, "mesh" );
                tableRagdoll.write( writer, "ragdoll" );
            }

            static void writeLights( DebugHUDSectionWriter& writer, const GameObjectManager& manager )
            {
                uint32 lightCount  = 0;
                uint32 shadowCount = 0;
                manager.forEachComponentOfType<LightComponent>( writer.getSceneIterationKey(), [&lightCount, &shadowCount]( const LightComponent* pLight )
                {
                    ++lightCount;
                    shadowCount += pLight->castsShadow() ? 1u : 0u;
                } );
                writer.addLineFormat( "lights", "%#", lightCount );
                writer.addLineFormat( "shadow casting lights", "%#", shadowCount );
                RenderDebugRegistrySubsystem* const pDebug = engine::findSubsystem<RenderDebugRegistrySubsystem>();
                if ( pDebug == nullptr )
                    return;
                pDebug->requestStats();
                uint32                 passCount = 0;
                uint64                 drawCount = 0;
                const RenderFrameStats stats     = pDebug->getStats();
                for ( const RenderPassStats& pass : stats._listPass )
                {
                    if ( string_view( pass._passName ).find( "Shadow" ) == string_view::npos )
                        continue;
                    ++passCount;
                    drawCount += pass._drawCount;
                }
                writer.addLineFormat( "shadow passes", "%# (%# draws)", passCount, drawCount );
            }

            static void writeParticles( DebugHUDSectionWriter& writer, const GameObjectManager& manager )
            {
                uint32 componentCount = 0;
                uint32 playingCount   = 0;
                uint32 emitterCount   = 0;
                uint64 particleCount  = 0;
                manager.forEachComponentOfType<VFXComponent>( writer.getSceneIterationKey(), [&]( const VFXComponent* pEffect )
                {
                    ++componentCount;
                    playingCount += pEffect->isPlaying() ? 1u : 0u;
                    emitterCount += pEffect->getEmitterCount();
                    particleCount += pEffect->getCPUAliveParticleCount();
                } );
                writer.addLineFormat( "effects", "%# (%# playing)", componentCount, playingCount );
                writer.addLineFormat( "emitters", "%#", emitterCount );
                writer.addLineFormat( "CPU particles", "%#", particleCount );
            }

            static void writeNetwork( DebugHUDSectionWriter& writer )
            {
                NetSessionSubsystem* const pSession = engine::findSubsystem<NetSessionSubsystem>();
                if ( pSession == nullptr || pSession->getRole() == NetSessionRole::None )
                {
                    writer.addLine( "network", "off" );
                    return;
                }
                const NetStatsReport report = pSession->makeStatsReport();
                writer.addLineFormat( "network", "%# connections", report._connectionCount );
                writer.addLineFormat( "sent", "%.1f KiB/s", report._sentBytesPerSecond / static_cast<float32>( constant::memory::kBytesPerKilobyte ) );
                writer.addLineFormat( "received", "%.1f KiB/s", report._receivedBytesPerSecond / static_cast<float32>( constant::memory::kBytesPerKilobyte ) );
                for ( const NetStatsReplicaEntry& replica : report._listReplicaEntry )
                {
                    fixed_string<constant::buffer::kMax128> label;
                    formatTruncated( label, "replicated %#", replica._name.c_str() );
                    writer.addLineFormat( label.view(), "%# updates, %# bytes", replica._updateCount, replica._byteCount );
                }
            }

            static void writeWorld( DebugHUDSectionWriter& writer )
            {
                const GameObjectManager* const pManager = engine::findActiveObjectManager();
                if ( pManager == nullptr )
                {
                    writer.addLine( "scene", "none" );
                    return;
                }
                writeLights( writer, *pManager );
                writeParticles( writer, *pManager );
                writer.addLineFormat( "nav agents", "%#", pManager->getSubsystem<SceneNavigationSubsystem>().getAgentCount() );
                writeNetwork( writer );
            }
        };
    } // namespace

    SW_DEBUG_HUD_SECTION( characters, "characters", "Characters by significance, LOD, animation", SceneSystemDebugSectionsInternal::kCharacterSectionOrder, DebugHUDSectionFlag::kNone,
                          &SceneSystemDebugSectionsInternal::writeCharacters );
    SW_DEBUG_HUD_SECTION( world, "world", "Lights, particles, navigation, network", SceneSystemDebugSectionsInternal::kWorldSectionOrder, DebugHUDSectionFlag::kNone,
                          &SceneSystemDebugSectionsInternal::writeWorld );
} // namespace sw
