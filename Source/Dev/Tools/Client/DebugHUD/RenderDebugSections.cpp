/**
 * @file RenderDebugSections.cpp
 * @brief 렌더링 런타임 디버그의 HUD 범주입니다. `occlusion`(가림 타일 · 가려진 프리미티브), `streaming`(텍스처 스트리밍: 요청 밉 대 올라온 밉 · 대기 · 메모리),
 *        `framedebug`(프레임 디버거 멈춤 지점), `cullviews`(컬링 시점마다 그린 수 · 빠진 수), `gpumemory`(GPU 자원이 차지한 메모리와 예산), `rendertargets`(렌더 타깃 목록),
 *        `materialchanges`(머티리얼을 바꾼 코드와 앞뒤 값). 게임 중에 에디터 렌더 디버거 창과 같은 값을 본다(유니티 Rendering Debugger 의 런타임 화면 자리).
 * @details 이미 있는 값에서 읽기만 한다: 가림 타일 CPU 사본(`FrameRenderer::getOcclusionSnapshot`), 프로파일러 카운터(`RT.TextureStreaming.*` · `RT.TextureUpload.waiting`),
 *          `RenderDebugRegistrySubsystem`. 꺼진 섹션은 아무것도 읽지 않는다(HUD 계약).
 */
#include "pch.h"

#include "Core/Algorithm/CompareUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/StringBuilder.h"

#include "Dev/Engine/System/Console/DebugHUDRegistrySubsystem.h"
#include "Dev/Engine/System/Console/DebugHUDSectionWriter.inl"
#include "Dev/Tools/Client/Render/MaterialChangeHistorySubsystem.h"
#include "Dev/Tools/Client/Render/OcclusionTileStats.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Diagnostics/RenderTargetRegistrySubsystem.h"
#include "Engine/Rendering/Graphics/RHI/Diagnostics/RHIMemoryTracker.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/RHI.h"
#include "Engine/Rendering/Renderer/Diagnostics/RenderDebugRegistrySubsystem.h"
#include "Engine/Rendering/Renderer/Frame/FrameRenderer.h"
#include "Engine/Rendering/Renderer/Frame/FrameRendererSubsystem.h"
#include "Engine/Rendering/Renderer/RHISubsystem.h"
#include "Engine/Rendering/Visual/Component/MeshComponent.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"
#include "Engine/World/Scene/SceneSubsystem.h"

#include "Foundation/Reflection/EnumNameCache.h"

namespace sw
{
    namespace
    {
        struct RenderDebugSectionsInternal
        {
            /** @brief 바이트를 메가바이트로 보이는 배율입니다. */
            static constexpr float64 kBytesPerMegabyte = static_cast<float64>( constant::memory::kBytesPerMegabyte );
            /** @brief 섹션 순서 값입니다 — 엔진 `draw`(20) 와 `memory`(30) 사이. */
            static constexpr int32 kCullViewsOrder       = 21;
            static constexpr int32 kOcclusionOrder       = 22;
            static constexpr int32 kGPUMemoryOrder       = 23;
            static constexpr int32 kStreamingOrder       = 24;
            static constexpr int32 kRenderTargetsOrder   = 25;
            static constexpr int32 kFrameDebuggerOrder   = 26;
            static constexpr int32 kMaterialChangesOrder = 27;
            /** @brief HUD 에 적는 항목 수입니다(Debug Stats 창 · `hud.print` 는 전부 적는다). */
            static constexpr size_t kMaxCullViews       = 12;
            static constexpr size_t kMaxGPUAllocations  = 6;
            static constexpr size_t kMaxRenderTargets   = 12;
            static constexpr size_t kMaxMaterialChanges = 8;

            static float64 toMegabytes( uint64 bytes ) { return static_cast<float64>( bytes ) / kBytesPerMegabyte; }

            /** @brief 프로파일러 카운터 @p key 의 마지막 프레임 값입니다. */
            static uint64 readCounter( ProfileKey key )
            {
                FrameProfilerSubsystem& profiler = engine::getSubsystem<FrameProfilerSubsystem>();
                return profiler.getLastFrameCount( profiler.registerScope( key.c_str() ) );
            }

            static void writeOcclusion( DebugHUDSectionWriter& writer )
            {
                const FrameRendererSubsystem* const           pRenderer = engine::findSubsystem<FrameRendererSubsystem>();
                const shared_ptr<const OcclusionTileSnapshot> pSnapshot = pRenderer != nullptr ? pRenderer->getFrameRenderer().getOcclusionSnapshot() : nullptr;
                if ( pSnapshot == nullptr || pSnapshot->isValid() == false )
                {
                    // 가림 판정이 꺼져 있거나(`-gv_occlusionCulling`) 컬링이 없는 백엔드다 — 사본이 없다.
                    writer.addLine( "tiles", "off" );
                    return;
                }
                const OcclusionTileStats stats = OcclusionTileStats::make( *pSnapshot );
                writer.addLineFormat( "tiles", "%# x %# (%# px)", pSnapshot->_columns, pSnapshot->_rows, pSnapshot->_tileSize );
                writer.addLineFormat( "covered", "%# / %#", stats._coveredTileCount, stats._tileCount );
                writer.addLineFormat( "nearest depth", "%.4f", static_cast<float64>( stats._nearestDepth ) );

                GameObjectManager* const pManager = engine::ActiveSceneUtil::findActiveObjectManager();
                if ( pManager == nullptr )
                    return;
                vector<float4> listSphere;
                for ( const MeshComponent* pMesh : pManager->getPrimitiveRegistry().getAll() )
                {
                    float3  center{};
                    float32 radius = 0.0f;
                    if ( pMesh != nullptr && pMesh->getWorldBounds( center, radius ) )
                        listSphere.push_back( float4{ center._x, center._y, center._z, radius } );
                }
                const uint32 occludedCount = OcclusionTileStats::countOccludedSpheres( *pSnapshot, vector_reference<const float4>( listSphere ) );
                writer.addLineFormat( "occluded", "%# / %# primitives", occludedCount, static_cast<uint32>( listSphere.size() ) );
            }

            static void writeStreaming( DebugHUDSectionWriter& writer )
            {
                const uint64 textureCount = readCounter( ProfileKey::kTextureStreamingTextures );
                const uint64 belowWanted  = readCounter( ProfileKey::kTextureStreamingBelowWanted );
                writer.addLineFormat( "textures", "%# streaming", textureCount );
                // 원하는 밉보다 거친 밉만 올라온 텍스처(요청 밉 대 올라온 밉) — 0 이 아니면 스트리밍이 따라오는 중이거나 예산이 모자라다.
                StringBuilder<constant::buffer::kMax64> belowWantedText;
                belowWantedText.appendFormat( "%# (%# mips)", belowWanted, readCounter( ProfileKey::kTextureStreamingMissingMips ) );
                writer.addLine( "below wanted mip", belowWantedText.view(), belowWanted > 0 ? DebugHUDLineStyle::Warning : DebugHUDLineStyle::Neutral );
                writer.addLineFormat( "uploads waiting", "%#", readCounter( ProfileKey::kTextureUploadWaiting ) );
                writer.addLineFormat( "resident", "%.1f MB", static_cast<float64>( readCounter( ProfileKey::kTextureStreamingResidentBytes ) ) / kBytesPerMegabyte );
                writer.addLineFormat( "pool", "%.1f MB", static_cast<float64>( readCounter( ProfileKey::kTextureStreamingPoolBytes ) ) / kBytesPerMegabyte );
                writer.addLineFormat( "in flight", "%.1f MB", static_cast<float64>( readCounter( ProfileKey::kTextureStreamingBytesInFlight ) ) / kBytesPerMegabyte );
            }

            static void writeFrameDebugger( DebugHUDSectionWriter& writer )
            {
                RenderDebugRegistrySubsystem* const pDebug = engine::findSubsystem<RenderDebugRegistrySubsystem>();
                if ( pDebug == nullptr )
                    return;
                const FrameDebuggerSettings settings = pDebug->getFrameDebugger();
                if ( settings._bEnabled == SW_FALSE )
                {
                    writer.addLine( "frame debugger", "off (framedebug <pass> <draw>)" );
                    return;
                }
                writer.addLine( "stop pass", settings._stopPass.empty() ? string_view{ "(whole frame)" } : string_view{ settings._stopPass }, DebugHUDLineStyle::Warning );
                writer.addLineFormat( "stop draw", "%#", settings._stopDraw );
                vector<FrameDebugDrawEvent> listEvent;
                pDebug->copyDrawEvents( listEvent );
                uint32 skippedCount = 0;
                for ( const FrameDebugDrawEvent& event : listEvent )
                {
                    skippedCount += event._bSkipped != SW_FALSE ? 1u : 0u;
                }
                writer.addLineFormat( "draws", "%# drawn, %# skipped", static_cast<uint32>( listEvent.size() ) - skippedCount, skippedCount );
            }

            /** @brief 컬링 시점(장면 · 그림자 캐스케이드 · 국소 그림자 · 비 가림)마다의 그린 수와 빠진 까닭입니다. 읽는 동안만 컬링이 세고 몇 프레임 늦게 되읽는다. */
            static void writeCullViews( DebugHUDSectionWriter& writer )
            {
                const FrameRendererSubsystem* const pSubsystem = engine::findSubsystem<FrameRendererSubsystem>();
                if ( pSubsystem == nullptr )
                    return;
                FrameRenderer& renderer = pSubsystem->getFrameRenderer();
                renderer.requestCullReasons();
                vector<RenderViewCullStats> listView;
                renderer.copyViewCullStats( listView );
                writer.addLineFormat( "views", "%#", static_cast<uint32>( listView.size() ) );
                for ( size_t index = 0; index < writer.getShownCount( listView.size(), kMaxCullViews ); ++index )
                {
                    const RenderViewCullStats&             view = listView[index];
                    fixed_string<constant::buffer::kMax64> label;
                    formatTruncated( label, "%# %#", getEnumName( view._type ), view._index );
                    writer.addLineFormat( label.view(), "%# drawn, %# frustum, %# occluded", view._visibleInstances, view._frustumCulled, view._occluded );
                }
            }

            /** @brief GPU 자원이 지금 차지한 메모리입니다: 드라이버 사용량 · 예산, 종류마다의 합, 큰 자원. 예산을 넘으면 OS 가 자원을 내쫓기 시작한다. */
            static void writeGPUMemory( DebugHUDSectionWriter& writer )
            {
                const RHISubsystem* const pRHISubsystem = engine::findSubsystem<RHISubsystem>();
                const RHI* const          pRHI          = pRHISubsystem != nullptr ? pRHISubsystem->findRHI() : nullptr;
                if ( pRHI == nullptr || pRHI->hasDevice() == false )
                    return;
                const RHIMemoryTracker& tracker = pRHI->getDevice().getMemoryTracker();
                const RHIMemorySummary  summary = tracker.makeSummary();
                writer.addLineFormat( "tracked", "%.1f MB in %# resources", toMegabytes( summary._trackedBytes ), summary._liveCount );
                if ( summary._budget._bUsageKnown != 0 && summary._budget._bBudgetKnown != 0 )
                {
                    const bool                             bOver = summary._budget._usageBytes > summary._budget._budgetBytes;
                    fixed_string<constant::buffer::kMax64> text;
                    formatTruncated( text, "%.1f / %.1f MB", toMegabytes( summary._budget._usageBytes ), toMegabytes( summary._budget._budgetBytes ) );
                    writer.addLine( "driver usage / budget", text.view(), bOver ? DebugHUDLineStyle::Warning : DebugHUDLineStyle::Neutral );
                }
                if ( summary._bOutsideKnown != SW_FALSE )
                    writer.addLineFormat( "outside engine", "%.1f MB", static_cast<float64>( summary._outsideBytes ) / kBytesPerMegabyte );
                for ( const RHIMemoryType type : tracker.makeTypeOrderByLiveBytes() )
                {
                    const RHIMemoryTypeStats stats = tracker.getStats( type );
                    if ( stats._liveCount + stats._unknownSizeCount > 0 )
                        writer.addLineFormat( getEnumName( type ), "%.1f MB (%#)", toMegabytes( stats._liveBytes ), stats._liveCount + stats._unknownSizeCount );
                }
                vector<RHIMemoryResourceEntry> listAllocation;
                tracker.collectResources( listAllocation );
                VectorUtil::sort( listAllocation, Descending<&RHIMemoryResourceEntry::_bytes>{} );
                for ( size_t index = 0; index < writer.getShownCount( listAllocation.size(), kMaxGPUAllocations ); ++index )
                {
                    const RHIMemoryResourceEntry& allocation = listAllocation[index];
                    writer.addLineFormat( allocation._label.empty() ? string_view{ "(unnamed)" } : string_view{ allocation._label }, "%.1f MB %#", toMegabytes( allocation._bytes ), getEnumName( allocation._type ) );
                }
            }

            /** @brief 이번 프레임 구성의 렌더 타깃 목록입니다. 그림은 `gpu.show <이름>` 과 에디터 렌더 타깃 창이 보인다. */
            static void writeRenderTargets( DebugHUDSectionWriter& writer )
            {
                const RenderTargetRegistrySubsystem* const pRegistry = engine::findSubsystem<RenderTargetRegistrySubsystem>();
                if ( pRegistry == nullptr )
                    return;
                vector<RenderTargetInfo> listTarget;
                pRegistry->snapshot( listTarget );
                writer.addLineFormat( "targets", "%# (gpu.show <name>)", static_cast<uint32>( listTarget.size() ) );
                for ( size_t index = 0; index < writer.getShownCount( listTarget.size(), kMaxRenderTargets ); ++index )
                {
                    const RenderTargetInfo& target = listTarget[index];
                    writer.addLineFormat( target._name, "%# x %# %# by %#", target._width, target._height, getEnumName( target._format ), target._listProducer.empty() ? "-" : target._listProducer.back().c_str() );
                }
            }

            /** @brief 최근 머티리얼 변경입니다: 무엇을, 앞 값 -> 새 값, 바꾼 코드. */
            static void writeMaterialChanges( DebugHUDSectionWriter& writer )
            {
                const MaterialChangeHistorySubsystem* const pHistory = engine::findSubsystem<MaterialChangeHistorySubsystem>();
                if ( pHistory == nullptr )
                    return;
                writer.addLine( "recording", pHistory->isRecording() ? "on" : "off (material.changes on)" );
                vector<MaterialChangeRecord> listRecord;
                pHistory->copyRecords( listRecord );
                for ( size_t index = 0; index < writer.getShownCount( listRecord.size(), kMaxMaterialChanges ); ++index )
                {
                    const MaterialChangeRecord&             record = listRecord[index];
                    fixed_string<constant::buffer::kMax128> label;
                    formatTruncated( label, "%# %# %#", getEnumName( record._type ), record._ownerName.c_str(), record._name.c_str() );
                    writer.addLineFormat( label.view(), "%# -> %# x%#", record._previous.c_str(), record._current.c_str(), record._count );
                    writer.addLine( "  by", pHistory->findCaller( record._stack ) );
                }
            }
        };
    } // namespace

    SW_DEBUG_HUD_SECTION( cullviews, "cullviews", "Culling by view", RenderDebugSectionsInternal::kCullViewsOrder, DebugHUDSectionFlag::kNone, &RenderDebugSectionsInternal::writeCullViews );
    SW_DEBUG_HUD_SECTION( gpumemory, "gpumemory", "GPU memory", RenderDebugSectionsInternal::kGPUMemoryOrder, DebugHUDSectionFlag::kNone, &RenderDebugSectionsInternal::writeGPUMemory );
    SW_DEBUG_HUD_SECTION( rendertargets, "rendertargets", "Render targets", RenderDebugSectionsInternal::kRenderTargetsOrder, DebugHUDSectionFlag::kNone, &RenderDebugSectionsInternal::writeRenderTargets );
    SW_DEBUG_HUD_SECTION( materialchanges, "materialchanges", "Material changes", RenderDebugSectionsInternal::kMaterialChangesOrder, DebugHUDSectionFlag::kNone, &RenderDebugSectionsInternal::writeMaterialChanges );
    SW_DEBUG_HUD_SECTION( occlusion, "occlusion", "Occlusion", RenderDebugSectionsInternal::kOcclusionOrder, DebugHUDSectionFlag::kNone, &RenderDebugSectionsInternal::writeOcclusion );
    SW_DEBUG_HUD_SECTION( streaming, "streaming", "Texture streaming", RenderDebugSectionsInternal::kStreamingOrder, DebugHUDSectionFlag::kUsesFrameProfiler, &RenderDebugSectionsInternal::writeStreaming );
    SW_DEBUG_HUD_SECTION( framedebug, "framedebug", "Frame debugger", RenderDebugSectionsInternal::kFrameDebuggerOrder, DebugHUDSectionFlag::kNone, &RenderDebugSectionsInternal::writeFrameDebugger );
} // namespace sw
