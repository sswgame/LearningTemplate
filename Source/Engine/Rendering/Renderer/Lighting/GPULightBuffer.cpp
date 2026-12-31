#include "pch.h"

#include "Engine/Rendering/Renderer/Lighting/GPULightBuffer.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Container/EnumArray.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/LogOnce.h"
#include "Core/Log/Logger.h"
#include "Core/Math/Frustum.h"
#include "Core/Math/MathUtil.h"
#include "Core/Memory/Memory.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Data/Asset/AssetManager.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Material/MaterialCache.h"
#include "Engine/Rendering/Graphics/Material/MaterialChangeLog.h"
#include "Engine/Rendering/Graphics/RHI/Command/IRHICommandList.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHIUploadPhase.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ComputeShaderParameters.h"
#include "Engine/Rendering/Graphics/Shader/Binding/GPUCullShader.h"
#include "Engine/Rendering/Renderer/Lighting/FrameShadowData.h"
#include "Engine/Rendering/Renderer/Lighting/LTCTable.h"
#include "Engine/Rendering/Renderer/Lighting/SceneVoxelizer.h"
#include "Engine/Rendering/Visual/Component/DirectionalLightComponent.h"
#include "Engine/Rendering/Visual/Component/LightProbeVolumeComponent.h"
#include "Engine/Rendering/Visual/Component/PointLightComponent.h"
#include "Engine/Rendering/Visual/Component/ReflectionProbeComponent.h"
#include "Engine/Rendering/Visual/Component/SpotLightComponent.h"
#include "Engine/World/Environment/Sky/SkyLightCache.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Registry/PrimitiveRegistry.h"
#include "Engine/World/Object/GameObject/Subsystem/ISceneSubsystem.h"
#include "Engine/World/Scene/Scene.h"

namespace sw
{
    /** @brief 그리드 생산자 하나가 하는 일입니다. */
    struct GPULightBuffer::ProducerInfo
    {
        void ( *_pUpdateGrid )( GPULightBuffer& self, const RHIUploadPhase& phase, const vector<float4x4>& listGridViewProj ); ///< 그리드를 만듭니다
        const RHIStructuredBuffer* ( *_pFindGridBuffer )( const GPULightBuffer& self );                                        ///< 그리드가 담긴 버퍼(없으면 nullptr)
        bool _bCompute;                                                                                                        ///< 컴퓨트가 만듭니다

        /** @brief 생산자 하나의 구현입니다. 생산자를 더하면 아래에 특수화 하나를 더한다(빠지면 표가 컴파일되지 않는다). */
        template <LightGridProducer kProducer>
        struct Of;
    };

    /**
     * @brief `-gv_realtimeProbeRayCount=N`: 실시간 프로브 볼륨의 프로브당 광선 수를 N 으로 덮어씁니다(0 이면 볼륨의 `_realtimeRayCount`) — 광선 수별 GPU 시간(RealtimeProbeUpdateSweep)을 한 씬으로 잽니다.
     * @details 프로브 수는 볼륨의 `_spacing` 이 정해서 씬 파일로 가른다(`game/maps/hub/realtimegi_dense` · `realtimegi_sparse`).
     *          GI 품질 · 비용 설정이라 배포본에도 둔다 — 언리얼 Lumen 의 광선 수 · 갱신 cvar(`r.Lumen.*`, 확장성 묶음 sg.GlobalIlluminationQuality 가 고른다)와 같은 자리다.
     */
    SW_GLOBAL_VARIABLE( int32, gv_realtimeProbeRayCount, 0, "실시간 프로브 볼륨의 프로브당 광선 수 덮어쓰기(0 이면 볼륨의 값)" );
    /** @brief `-gv_realtimeProbeUpdatePeriod=N`: 실시간 프로브 볼륨의 갱신 주기(프레임)를 N 으로 덮어씁니다(0 이면 볼륨의 `_realtimeUpdatePeriod`). 광선 수와 같은 GI 비용 설정이다. */
    SW_GLOBAL_VARIABLE( int32, gv_realtimeProbeUpdatePeriod, 0, "실시간 프로브 볼륨의 갱신 주기(프레임) 덮어쓰기(0 이면 볼륨의 값)" );

    namespace
    {
        struct GPULightBufferInternal
        {
            /**
             * @brief @p bWantsUAV 면 UAV 가 있는 버퍼로 잡아 보고, 백엔드가 거절하면 UAV 없이 다시 잡습니다. 거절은 @p inoutUAVDenied 에 남아 다음부터 UAV 를 요청하지 않는다(다시 잡아도 같다).
             * @param outbDeniedNow 이번에 처음 거절됐으면 true 다. 부르는 쪽이 자기 오류 글을 남긴다.
             * @return 버퍼를 잡았으면 true 입니다.
             */
            [[nodiscard]] static bool tryEnsureCapacityPreferUAV( IRHIDevice* pDevice, RHIStructuredBuffer& buffer, uint32 stride, uint32 count, bool bWantsUAV, uint8& inoutUAVDenied,
                                                                  bool& outbDeniedNow )
            {
                const bool bUAV   = bWantsUAV && inoutUAVDenied == SW_FALSE;
                const bool bReady = buffer.ensureCapacity( pDevice, stride, count, bUAV ? kRHIStructuredReadWriteUsage : kRHIStructuredReadUsage, true, bUAV, nullptr );
                outbDeniedNow     = bReady == false && bUAV;
                if ( outbDeniedNow == false )
                    return bReady;
                inoutUAVDenied = SW_TRUE;
                return buffer.ensureCapacity( pDevice, stride, count, kRHIStructuredReadUsage, true, false, nullptr );
            }

            /** @brief SH9 프로브 하나의 GPU 원소(`SH9Color::kGPUFloat4Count` 개)를 붙입니다. */
            static void appendSH9( const SH9Color& probe, vector<float4>& inoutListElement )
            {
                float4 arrElement[SH9Color::kGPUFloat4Count];
                probe.makeGPUElement( arrElement );
                inoutListElement.insert( inoutListElement.end(), arrElement, arrElement + SH9Color::kGPUFloat4Count );
            }

            /** @brief 옥타헤드럴 텍셀을 텍셀마다 float4 하나(rgb, a 는 0)로 붙입니다. */
            static void appendTexels( const vector<float3>& listTexel, vector<float4>& inoutListElement )
            {
                for ( const float3& texel : listTexel )
                {
                    inoutListElement.push_back( float4{ texel._x, texel._y, texel._z, 0.0f } );
                }
            }

            /** @brief 반사 데이터 하나가 차지하는 원소 수입니다 — 텍셀과, GPU 가 거를 데이터면 뒤에 붙는 원본 밉 사슬. */
            static uint32 computeReflectionElementCount( const ReflectionProbeAsset& data )
            {
                size_t elementCount = data._listTexel.size();
                for ( const OctahedralRadianceMap::Mip& mip : data._filterSource._listMip )
                {
                    elementCount += mip._listTexel.size();
                }
                return static_cast<uint32>( elementCount );
            }

            /** @brief 반사 데이터 하나의 텍셀을 붙입니다. GPU 가 거를 데이터면 원본 밉 사슬과 일 하나도 붙인다. */
            static void appendReflection( const ReflectionProbeAsset& data, LightProbeElements& inoutElements )
            {
                vector<float4>& listElement = inoutElements._listElement;
                const uint32    firstTexel  = static_cast<uint32>( listElement.size() );
                appendTexels( data._listTexel, listElement );
                if ( data._filterSource._listMip.empty() )
                    return;
                ReflectionFilterJob job;
                job._firstTexel       = firstTexel;
                job._resolution       = data._resolution;
                job._levelCount       = data._levelCount;
                job._sampleCount      = data._filterSampleCount;
                job._firstSourceTexel = static_cast<uint32>( listElement.size() );
                job._sourceResolution = data._filterSource.getResolution();
                job._sourceMipCount   = data._filterSource.getMipCount();
                inoutElements._listFilterJob.push_back( job );
                for ( const OctahedralRadianceMap::Mip& mip : data._filterSource._listMip )
                {
                    appendTexels( mip._listTexel, listElement );
                }
            }

            /** @brief 그리드를 만들지 못한 이유를 남깁니다. 프로세스에서 한 번이다(어느 이유든). */
            static void reportGridFailure( const utf8* pReason, uint32 viewIndex )
            {
                SW_LOG_ERROR_ONCE_ID( "GPULightBuffer.LightGridViewView", "Light grid for view %# %# - that view walks every light", viewIndex, pReason );
            }

            /// @brief IES 프로필 원본 열쇠의 둘째 단어입니다. 첫 단어가 판의 주소라 컴포넌트 번호와 같아지더라도 판 번호가 이 값일 일은 없다.
            static constexpr uint64 kLightProfileKeyTag = 0x1E5F0000'0000ull;

            /**
             * @brief 프로브 볼륨 하나를 라이트 원소(binding_slots.hlsli 8 절의 SW_LIGHT_TYPE_PROBE_VOLUME 배치)로 만들고, 그 프로브들의 SH9 원소 자리를 잡습니다.
             * @details 경계 구는 상자의 외접구다 — 라이트 그리드가 점광과 같은 식으로 클러스터에 넣는다. 수와 번호는 실수로 싣는다(2^24 안이면 정확하다).
             */
            static GPULight makeProbeVolumeElement( const LightProbeVolumeComponent& volume, const LightProbeGrid& grid, LightProbeElementBuilder& inoutProbeElement )
            {
                const uint32 probeBase = inoutProbeElement.appendBakedVolume( volume.getComponentID(), volume.getProbeDataRevision(), grid );
                return makeVolumeElementFor( grid._layout, probeBase );
            }

            /**
             * @brief 실시간 갱신 볼륨의 라이트 원소를 만들고, 프로브 버퍼에 자리(프로브마다 0 으로 채운 SH9 원소와 가시성 모먼트)를 잡습니다. 값은 GPU 의 프로브 갱신(`probe_update.hlsl`)이 프레임마다 덮어쓴다.
             * @details 소비 셰이더는 베이크 볼륨과 같은 원소를 읽는다 — 다른 길이 없다. 자리 번호(`_params.w`)가 갱신 컴퓨트의 쓰기 위치이기도 하다.
             *          모먼트 자리(`_extra.x`, 있음 `_extra.y` = 1)는 실시간 볼륨만 있다 — 소비 셰이더가 체비쇼프 가시성으로 벽 너머 프로브를 줄인다(binding_slots.hlsli 8 절).
             */
            static GPULight appendRealtimeProbeVolumeElement( const LightProbeGridLayout& layout, LightProbeElementBuilder& inoutProbeElement )
            {
                const LightProbeElementBuilder::RealtimeSlot slot    = inoutProbeElement.appendRealtimeVolume( layout.getProbeCount() );
                GPULight                                     element = makeVolumeElementFor( layout, slot._probeBase );
                element._extra                                       = float4{ static_cast<float32>( slot._visibilityBase ), 1.0f, 0.0f, 0.0f };
                return element;
            }

            /** @brief 머티리얼 렌더 값의 변경 기록입니다. 엔진 서비스가 없으면 nullptr 입니다(그때는 값 변경을 적는 쪽도 없다). */
            static const MaterialChangeLog* findMaterialValueLog()
            {
                MaterialCache* const pCache = AssetManager::findAssetCache<MaterialCache>( engine::EngineScopeUtil::findSubsystem<AssetManager>() );
                return pCache != nullptr ? &pCache->getRenderValueLog() : nullptr;
            }

            /** @brief 복셀 장면이 따라야 할 지금 세대 묶음입니다. 모으기 전에 읽는다 — 모으는 중에 오른 값은 다음 프레임이 다시 본다. */
            static LightProbeVolumeComponent::RealtimeVoxelSceneVersion captureVoxelSceneVersion( const PrimitiveRegistry& primitives )
            {
                const MaterialChangeLog* const pValueLog = findMaterialValueLog();
                return LightProbeVolumeComponent::RealtimeVoxelSceneVersion{ primitives.getSetGeneration(), primitives.getMeshChangeGeneration(), pValueLog != nullptr ? pValueLog->getGeneration() : 0u };
            }

            /**
             * @brief 프리미티브가 드나들거나 움직이거나 발광 값이 바뀐 뒤의 복셀 장면입니다 — 그 사이 바뀐 메시 칸만 다시 모으고(`SceneVoxelizer::updateScene`), 기록이 모자라면 다시 만듭니다.
             * @details 움직인 칸은 GPUScene 빌더가 지난 프레임에 가져간 더티다(빛을 빌더보다 먼저 모은다). 격자는 한 프레임 늦게 따라간다. 가리개가 아니거나 격자 밖인 칸의 변화(움직이는 투사체 스폰 · 소멸, 반투명, 먼 곳)는 장면을 그대로 둔다 — 같은 포인터라 GPU 가 다시 칠하지도 않는다.
             *          모은 것이 바뀌면 사본을 고쳐 새 포인터로 넣는다(지난 장면은 렌더 스레드가 칠한 장면으로 들고 있다).
             *          머티리얼 값은 메시 칸의 기록에 남지 않아 머티리얼 쪽 기록으로 칸을 찾는다. 발광 목록이 달라지면 GPU 가 격자 전체를 다시 칠한다.
             */
            static shared_ptr<const SceneVoxelizeInput> refreshVoxelScene( shared_ptr<const SceneVoxelizeInput> pCached, const PrimitiveRegistry& primitives, Material* pSceneDefault,
                                                                           const LightProbeVolumeComponent& volume, const LightProbeVolumeComponent::RealtimeVoxelSceneVersion& cachedVersion,
                                                                           const LightProbeVolumeComponent::RealtimeVoxelSceneVersion& version, LightProbeElementBuilder& inoutProbeElement )
            {
                vector<uint32>& listChangedSlot = inoutProbeElement.getMutableMeshChangeScratch();
                listChangedSlot.clear();
                if ( primitives.collectMeshChanges( cachedVersion._meshChangeGeneration, listChangedSlot ) == false )
                {
                    shared_ptr<const SceneVoxelizeInput> pRebuilt = make_shared<SceneVoxelizeInput>( SceneVoxelizer::makeScene( primitives, pSceneDefault, volume.computeRealtimeVoxelBounds(), volume.getVoxelSize() ) );
                    volume.setRealtimeVoxelScene( pRebuilt, version );
                    return pRebuilt;
                }
                if ( cachedVersion._materialValueGeneration != version._materialValueGeneration )
                {
                    const MaterialChangeLog* const pValueLog        = findMaterialValueLog();
                    vector<const void*>&           listChangedOwner = inoutProbeElement.getMutableChangedOwnerScratch();
                    const bool                     bOwnersKnown     = pValueLog != nullptr && pValueLog->collectChangedOwners( cachedVersion._materialValueGeneration, version._materialValueGeneration, listChangedOwner );
                    SceneVoxelizer::appendMaterialChangeSlots( primitives, pSceneDefault, bOwnersKnown ? &listChangedOwner : nullptr, listChangedSlot );
                }
                if ( listChangedSlot.empty() )
                {
                    volume.setRealtimeVoxelScene( pCached, version );
                    return pCached;
                }
                SceneVoxelizeInput updated = *pCached; // 정적 층은 나눠 든다 — 움직이는 목록만 베낀다
                if ( SceneVoxelizer::updateScene( updated, primitives, pSceneDefault, listChangedSlot ) )
                    pCached = make_shared<SceneVoxelizeInput>( std::move( updated ) );
                volume.setRealtimeVoxelScene( pCached, version );
                return pCached;
            }

            /**
             * @brief 실시간 볼륨 하나를 라이트 목록 · 프로브 자리 · 갱신 요청 목록에 넣습니다. 복셀 장면 캐시가 낡았으면(상자 · 칸 크기 · 프리미티브 집합이 바뀜) 여기서 다시 만든다.
             */
            static void appendRealtimeVolume( const Scene& scene, const GameObjectManager& manager, const LightProbeVolumeComponent& volume, vector<GPULight>& inoutList, LightProbeElementBuilder& inoutProbeElement,
                                              vector<RealtimeProbeRequest>& inoutListRequest )
            {
                const PrimitiveRegistry&                             primitives = manager.getPrimitiveRegistry();
                LightProbeVolumeComponent::RealtimeVoxelSceneVersion version    = captureVoxelSceneVersion( primitives );
                LightProbeVolumeComponent::RealtimeVoxelSceneVersion cachedVersion{};
                shared_ptr<const SceneVoxelizeInput>                 pVoxelScene = volume.findRealtimeVoxelScene( cachedVersion );
                // 발광을 보지 않는 볼륨은 머티리얼 값을 따라가지 않는다. 세대를 옛것으로 두어, 배율을 켜면 그때 밀린 변경을 모두 본다.
                if ( pVoxelScene != nullptr && volume.getRealtimeEmissiveIntensity() <= 0.0f )
                    version._materialValueGeneration = cachedVersion._materialValueGeneration;
                if ( pVoxelScene == nullptr )
                {
                    pVoxelScene = make_shared<SceneVoxelizeInput>( SceneVoxelizer::makeScene( primitives, scene.getMaterial(), volume.computeRealtimeVoxelBounds(), volume.getVoxelSize() ) );
                    volume.setRealtimeVoxelScene( pVoxelScene, version );
                }
                else if ( ( cachedVersion == version ) == false )
                {
                    pVoxelScene = refreshVoxelScene( std::move( pVoxelScene ), primitives, scene.getMaterial(), volume, cachedVersion, version, inoutProbeElement );
                }
                if ( pVoxelScene->_grid.isEmpty() )
                    return; // 상자가 유효하지 않다 — 갱신할 장면이 없다

                const LightProbeGridLayout layout = volume.computeLayout();
                RealtimeProbeRequest       request{};
                request._volumeElement = appendRealtimeProbeVolumeElement( layout, inoutProbeElement );
                // 하늘 가림 세기 — 소비 셰이더가 프로브의 하늘 보임(probe_update.hlsl 이 원소 6 의 w 에 쓴다)으로 반사 앰비언트를 가린다(binding_slots.hlsli 8 절 원소 배치).
                request._volumeElement._colorIntensity._w = volume.getRealtimeSkyOcclusion();
                request._volumeID                         = volume.getComponentID();
                request._probeCount                       = layout.getProbeCount();
                // 광선 수 · 주기는 스윕 스위치가 0 보다 크면 그 값이다(같은 씬으로 값만 바꿔 잰다).
                request._rayCount          = gv_realtimeProbeRayCount > 0 ? static_cast<uint32>( gv_realtimeProbeRayCount ) : volume.getRealtimeRayCount();
                request._updatePeriod      = gv_realtimeProbeUpdatePeriod > 0 ? static_cast<uint32>( gv_realtimeProbeUpdatePeriod ) : volume.getRealtimeUpdatePeriod();
                request._blend             = volume.getRealtimeBlend();
                request._bounceAlbedo      = volume.getBounceAlbedo();
                request._emissiveIntensity = volume.getRealtimeEmissiveIntensity();
                request._pVoxelScene       = std::move( pVoxelScene );
                inoutList.push_back( request._volumeElement );
                inoutListRequest.push_back( std::move( request ) );
            }

            /** @brief 격자 모양과 프로브 시작 번호로 볼륨 라이트 원소를 만듭니다(베이크와 실시간이 같은 원소를 쓴다). */
            static GPULight makeVolumeElementFor( const LightProbeGridLayout& layout, uint32 probeBase )
            {
                const float3 extent{ layout._spacing._x * static_cast<float32>( layout._countX - 1u ), layout._spacing._y * static_cast<float32>( layout._countY - 1u ),
                                     layout._spacing._z * static_cast<float32>( layout._countZ - 1u ) };
                const float3 center = layout._origin + extent * 0.5f;
                GPULight     element{};
                element._positionRadius = float4{ center._x, center._y, center._z, extent.getLength() * 0.5f };
                element._colorIntensity = float4{ layout._origin._x, layout._origin._y, layout._origin._z, 0.0f };
                element._directionType  = float4{ layout._spacing._x, layout._spacing._y, layout._spacing._z, static_cast<float32>( shaderslot::kLightTypeProbeVolume ) };
                element._params         = float4{ static_cast<float32>( layout._countX ), static_cast<float32>( layout._countY ), static_cast<float32>( layout._countZ ),
                                                  static_cast<float32>( probeBase ) };
                return element;
            }

            /**
             * @brief 반사 프로브 하나를 라이트 원소(binding_slots.hlsli 8 절의 SW_LIGHT_TYPE_REFLECTION_PROBE 배치)로 만들고, 그 옥타헤드럴 텍셀을 프로브 버퍼(t13)에 붙입니다.
             * @details 텍셀 하나가 float4 하나(rgb, a 는 0)다 — SH9 원소와 같은 버퍼라 텍스처 슬롯이 없는 에뮬 백엔드도 같은 길로 읽는다. 경계 구는 상자의 외접구다.
             */
            static GPULight makeReflectionProbeElement( const ReflectionProbeComponent& probe, const ReflectionProbeAsset& data, LightProbeElementBuilder& inoutProbeElement )
            {
                const float3 center     = probe.getWorldPosition();
                const float3 halfExtent = probe.getVolume()._halfExtents;
                const uint32 firstTexel = inoutProbeElement.appendReflectionProbe( probe.getComponentID(), probe.getProbeDataRevision(), data );
                const float3 captured   = probe.computeLocalCapturePosition( data );
                GPULight     element{};
                element._positionRadius = float4{ center._x, center._y, center._z, halfExtent.getLength() };
                element._colorIntensity = float4{ halfExtent._x, halfExtent._y, halfExtent._z, probe.getBlendDistance() };
                element._directionType  = float4{ captured._x, captured._y, captured._z, static_cast<float32>( shaderslot::kLightTypeReflectionProbe ) };
                element._params         = float4{ static_cast<float32>( data._resolution ), static_cast<float32>( data._levelCount ), static_cast<float32>( firstTexel ), 0.0f };
                return element;
            }

            /**
             * @brief GPU 구간으로 받을 수 있는 슬롯 수를 정합니다. GPU 생산자만 받습니다.
             * @details GPU 구간은 GPU 에서 채워져 CPU 가 내용을 모른다. CPU 생산자(`LightGrid::populate`)는 CPU 가 가진 목록만 그리드에 넣고, 그리드 없는 경로는
             *          구간의 죽은 슬롯까지 도므로, 둘 다 GPU 라이트를 제대로 그리지 못한다. 그래서 조용히 생산자를 바꾸지 않고 0 을 돌려준다(`update` 가 오류를 남기고 그리지 않는다).
             * @param requestedSlotCount 방출기들이 요청한 슬롯의 합(`VFXGPUSimulation::assignLightRanges`, 이미 `kMaxGPULight` 안이다).
             */
            static uint32 selectGPULightSlotCount( LightGridProducer producer, uint32 requestedSlotCount )
            {
                if ( GPULightBuffer::isComputeProducer( producer ) == false )
                    return 0;
                return MathUtil::min( requestedSlotCount, GPULightBuffer::kMaxGPULight );
            }
        };
        static_assert( shaderslot::kLightProbeFloat4Count == SH9Color::kGPUFloat4Count, "셰이더의 프로브 원소 수와 SH9Color 의 GPU 원소 수가 같아야 한다" );
    } // namespace

    void LightProbeElementBuilder::begin()
    {
        _listKeyScratch.clear();
        _listSourceScratch.clear();
        _listProfileSlotScratch.clear();
        _profileTable.begin();
        _elementCountScratch = 0;
        _ltcTableBaseScratch = constant::InvalidIndex::kUint32;
        _skyLight            = SkyLightConstants{};
    }

    uint32 LightProbeElementBuilder::computeLightProfileElementCount()
    {
        return MathUtil::align<uint32>( IESProfile::kBakedFloat4Count, shaderslot::kLightProbeFloat4Count );
    }

    int32 LightProbeElementBuilder::appendLightProfile( const hashed_string& path )
    {
        shared_ptr<const IESProfile> pProfile = _profileTable.findOrRequest( path );
        if ( pProfile == nullptr || pProfile->_listBakedValue.size() != static_cast<size_t>( IESProfile::kBakedFloat4Count ) * 4u )
            return shaderslot::kLightNoProfile;
        // 한 수집에서 같은 판은 한 자리를 나눠 쓴다.
        for ( const LightProfileSlot& slot : _listProfileSlotScratch )
        {
            if ( slot._pProfile == pProfile )
                return static_cast<int32>( slot._base );
        }
        const uint32 base = _elementCountScratch;
        // 열쇠는 판의 주소다(다시 읽으면 새 객체라 열쇠가 바뀐다). 둘째 단어는 컴포넌트 판 번호와 섞이지 않게 고른 표지다. 주소는 `_listProfileSlotBuilt` 가 쥐어 다른 객체에 다시 쓰이지 않는다.
        appendSource( static_cast<uint64>( reinterpret_cast<uintptr_t>( pProfile.get() ) ), GPULightBufferInternal::kLightProfileKeyTag, Source{ nullptr, nullptr, nullptr, 0, 0, pProfile.get() },
                      computeLightProfileElementCount() );
        _listProfileSlotScratch.push_back( LightProfileSlot{ std::move( pProfile ), base } );
        return static_cast<int32>( base );
    }

    uint32 LightProbeElementBuilder::computeLTCTableElementCount()
    {
        return MathUtil::align<uint32>( LTCTable::kFloat4Count, shaderslot::kLightProbeFloat4Count );
    }

    uint32 LightProbeElementBuilder::appendLTCTable()
    {
        if ( _ltcTableBaseScratch != constant::InvalidIndex::kUint32 )
            return _ltcTableBaseScratch;
        _ltcTableBaseScratch = _elementCountScratch;
        // 표는 컴파일된 상수 하나라 열쇠도 상수다. 컴포넌트 번호가 될 수 없는 값(스카이 라이트 열쇠 바로 아래)으로 다른 원본과 섞이지 않게 한다.
        appendSource( constant::InvalidIndex::kUint64 - 1u, 0, Source{ nullptr, nullptr, nullptr, 0, 1 }, computeLTCTableElementCount() );
        return _ltcTableBaseScratch;
    }

    uint32 LightProbeElementBuilder::appendBakedVolume( uint64 componentID, uint32 revision, const LightProbeGrid& grid )
    {
        const uint32 probeBase = _elementCountScratch / shaderslot::kLightProbeFloat4Count;
        appendSource( componentID, revision, Source{ &grid, nullptr, nullptr, 0 }, static_cast<uint32>( grid._listProbe.size() ) * SH9Color::kGPUFloat4Count );
        return probeBase;
    }

    uint32 LightProbeElementBuilder::computeRealtimeElementCount( uint32 probeCount )
    {
        const uint32 momentCount = probeCount * shaderslot::kProbeVisibilityFloat4Count;
        const uint32 roundedUp   = MathUtil::align<uint32>( momentCount, shaderslot::kLightProbeFloat4Count );
        return probeCount * shaderslot::kLightProbeFloat4Count + roundedUp;
    }

    LightProbeElementBuilder::RealtimeSlot LightProbeElementBuilder::appendRealtimeVolume( uint32 probeCount )
    {
        RealtimeSlot slot;
        slot._probeBase      = _elementCountScratch / shaderslot::kLightProbeFloat4Count;
        slot._visibilityBase = _elementCountScratch + probeCount * shaderslot::kLightProbeFloat4Count;
        // 0 자리의 내용은 수만 정한다. 컴포넌트 번호 0 은 쓰이지 않는 번호라 베이크 원본과 섞이지 않는다.
        appendSource( 0, probeCount, Source{ nullptr, nullptr, nullptr, probeCount }, computeRealtimeElementCount( probeCount ) );
        return slot;
    }

    uint32 LightProbeElementBuilder::appendReflectionProbe( uint64 componentID, uint32 revision, const ReflectionProbeAsset& data )
    {
        const uint32 firstTexel = _elementCountScratch;
        appendSource( componentID, revision, Source{ nullptr, &data, nullptr, 0 }, GPULightBufferInternal::computeReflectionElementCount( data ) );
        return firstTexel;
    }

    void LightProbeElementBuilder::appendSkyLight( const SkyLightData& data )
    {
        const ReflectionProbeAsset& reflection = data._reflection;
        _skyLight._location                    = float4{ static_cast<float32>( reflection._resolution ), static_cast<float32>( reflection._levelCount ), static_cast<float32>( _elementCountScratch ), 0.0f };
        data._ambient.makeGPUElement( _skyLight._arrAmbient );
        // 컴포넌트 번호가 될 수 없는 값이 스카이 라이트의 열쇠다 — 다른 원본과 섞이지 않는다.
        appendSource( constant::InvalidIndex::kUint64, data._revision, Source{ nullptr, nullptr, &data, 0 }, GPULightBufferInternal::computeReflectionElementCount( reflection ) );
    }

    void LightProbeElementBuilder::appendSource( uint64 keyA, uint64 keyB, const Source& source, uint32 elementCount )
    {
        _listKeyScratch.push_back( keyA );
        _listKeyScratch.push_back( keyB );
        _listSourceScratch.push_back( source );
        _elementCountScratch += elementCount;
    }

    void LightProbeElementBuilder::finish()
    {
        _profileTable.finish();
        if ( _listSourceScratch.empty() )
        {
            _pListElement.reset();
            _listKey.clear();
            _listProfileSlotBuilt.clear();
            return;
        }
        if ( _pListElement != nullptr && _listKeyScratch == _listKey )
            return;
        rebuildElements();
        _listKey.swap( _listKeyScratch );
        _listProfileSlotBuilt.swap( _listProfileSlotScratch );
    }

    void LightProbeElementBuilder::rebuildElements()
    {
        // 렌더 스레드가 지난 묶음을 아직 들고 있을 수 있어 새로 만든다(제자리에 쓰지 않는다). 열쇠가 바뀐 프레임에만 온다.
        shared_ptr<LightProbeElements> pElements    = make_shared<LightProbeElements>();
        vector<float4>* const          pListElement = &pElements->_listElement;
        pListElement->reserve( _elementCountScratch );
        for ( const Source& source : _listSourceScratch )
        {
            if ( source._pGrid != nullptr )
            {
                for ( const SH9Color& probe : source._pGrid->_listProbe )
                {
                    GPULightBufferInternal::appendSH9( probe, *pListElement );
                }
            }
            else if ( source._pReflection != nullptr )
            {
                GPULightBufferInternal::appendReflection( *source._pReflection, *pElements );
            }
            else if ( source._pSkyLight != nullptr )
            {
                GPULightBufferInternal::appendReflection( source._pSkyLight->_reflection, *pElements );
            }
            else if ( source._pProfile != nullptr )
            {
                // 수직 칸 넷을 float4 하나에(셰이더 LightProfile::evaluate 과 같은 차례), 프로브 단위로 올린 덧칸은 0 이다.
                const size_t           first    = pListElement->size();
                const vector<float32>& listBake = source._pProfile->_listBakedValue;
                for ( size_t index = 0; index + 3u < listBake.size(); index += 4u )
                {
                    pListElement->push_back( float4{ listBake[index], listBake[index + 1u], listBake[index + 2u], listBake[index + 3u] } );
                }
                pListElement->resize( first + computeLightProfileElementCount(), float4{} );
            }
            else if ( source._bLTCTable != 0 )
            {
                const size_t first = pListElement->size();
                for ( uint32 index = 0; index < LTCTable::kFloat4Count; ++index )
                {
                    pListElement->push_back( LTCTable::getElement( index ) );
                }
                pListElement->resize( first + computeLTCTableElementCount(), float4{} ); // 프로브 단위로 올린 덧칸
            }
            else
            {
                pListElement->resize( pListElement->size() + computeRealtimeElementCount( source._realtimeProbeCount ), float4{} ); // SH9 0 자리 + 모먼트 0 자리(모름)
            }
        }
        _pListElement = std::move( pElements );
    }

    void GPULightBuffer::collectSceneLights( const Scene* pScene, vector<GPULight>& outList, vector<LocalShadowLight>* pOutListShadowLight, LightProbeElementBuilder* pOutProbeElement,
                                             vector<GPULightCookie>* pOutListCookie, vector<RealtimeProbeRequest>* pOutListRealtimeProbe, const SkyLightData* pSkyLight )
    {
        outList.clear();
        if ( pOutListRealtimeProbe != nullptr )
            pOutListRealtimeProbe->clear();
        if ( pOutListCookie != nullptr )
            pOutListCookie->clear();
        if ( pOutProbeElement != nullptr )
            pOutProbeElement->begin();
        if ( pOutListShadowLight != nullptr )
            pOutListShadowLight->clear();
        if ( pScene == nullptr || pScene->getObjectManager() == nullptr )
        {
            if ( pOutProbeElement != nullptr )
                pOutProbeElement->finish();
            return;
        }

        const ComponentRegistry& registry = pScene->getObjectManager()->getComponentRegistry();
        // 그림자 플래그는 그림자 행렬을 만드는 쪽(Engine, FrameRenderer)과 같은 빛에 붙어야 한다. 고르는 규칙은 씬의 한 함수다.
        const DirectionalLightComponent* pShadowLight = DirectionalLightComponent::findShadowCasting( pScene->getObjectManager() );

        // 종류 순서로 돈다. 방향광이 0 이라 앞에 온다. 상한을 넘으면 뷰 밖 · 덜 중요한 빛부터 빠진다(`GPULightBuffer::cullLightsToLimit` — 목록 차례로 자르지 않는다). 원소의 필드는 빛이 스스로 쓴다
        // (`LightComponent::writeGPULight`). 여기는 종류를 모른다. 그림자 플래그만 씬이 고른 빛에 켠다.
        for ( uint32 lightType = 0; lightType < shaderslot::kLightTypeCount; ++lightType )
        {
            for ( const LightComponent* pLight : registry.getAll<LightComponent>( lightType ) )
            {
                if ( pLight == nullptr || pLight->isActiveInHierarchy() == false )
                    continue;

                GPULight light{};
                pLight->writeGPULight( light );
                if ( pLight == pShadowLight )
                    light._params._x = 1.0f;
                // LTC 표를 읽는 종류(면광원)는 표 자리를 `_params.w` 에 받는다. 표는 그런 빛이 있는 수집에만 붙고, 프로브 원소를 모으지 않는 경로(베이크)는 자리가 없어 그 빛이 0 이다.
                if ( LightTypeTable::hasFeature( lightType, LightFeatureFlags::AreaLTC ) && pOutProbeElement != nullptr )
                    light._params._w = static_cast<float32>( pOutProbeElement->appendLTCTable() );
                // 아틀라스 그림자를 받는 종류(방향광은 씬이 하나 고른다)이고 그림자를 켠 빛은 번호 · 정체 · 조명 채널(캐스터를 거른다)만 적는다. 아틀라스 슬롯(`_params.x`, `_params.w`)은 슬롯 수를 아는 쪽이 나눠 준다(FrameShadowData).
                const bool bShadowType = pOutListShadowLight != nullptr && LightTypeTable::hasFeature( lightType, LightFeatureFlags::LocalShadow );
                if ( bShadowType && pLight->castsShadow() )
                    pOutListShadowLight->push_back( LocalShadowLight{ static_cast<uint32>( outList.size() ), pLight->getLightingChannels(), pLight->getComponentID() } );
                // 빛별 옵션(조명 채널 · 쿠키 · IES)은 빛 원소 바로 뒤의 확장 원소에 싣는다. 옵션이 기본값인 빛은 원소를 붙이지 않는다.
                // IES 표는 프로브 버퍼에 붙으므로 프로브 원소를 모으지 않는 경로(베이크)에서는 그 빛이 프로필 없이 들어간다.
                GPULightExtension extension{};
                if ( LightTypeTable::hasFeature( lightType, LightFeatureFlags::Extension ) )
                    pLight->writeGPULightExtension( extension );
                const bool bProfileType = LightTypeTable::hasFeature( lightType, LightFeatureFlags::LightProfile ) && pOutProbeElement != nullptr;
                if ( bProfileType && pLight->getIESProfilePath().empty() == false )
                    extension._profileBase = pOutProbeElement->appendLightProfile( pLight->getIESProfilePath() );
                const bool   bExtension = LightTypeTable::hasFeature( lightType, LightFeatureFlags::Extension ) && extension.isDefault() == false;
                const uint32 headIndex  = static_cast<uint32>( outList.size() );
                if ( bExtension )
                    GPULightExtension::linkHead( light, headIndex + 1u );
                // 쿠키 칸은 2D 빛이면 빛 원소, 3D 빛이면 확장 원소의 `_extra.w` 에 적힌다(LightCookieAtlas::assignCells 는 원소 종류를 묻지 않는다).
                const hashed_string cookiePath = pLight->getCookieTexturePath();
                if ( pOutListCookie != nullptr && cookiePath.empty() == false )
                    pOutListCookie->push_back( GPULightCookie{ bExtension ? headIndex + 1u : headIndex, cookiePath } );
                outList.push_back( light );
                if ( bExtension )
                    outList.push_back( extension.makeElement() );
                // 빛 원소 바로 뒤에 붙는 원소(자유 모양 2D 빛의 변) — 셰이더가 그 빛의 개수 칸만큼 뒤를 읽는다.
                pLight->appendGPUTrailingElements( outList );
            }
        }

        // 파티클 라이트(점광, 그림자 없음)는 라이트 컴포넌트 뒤 · 2D 가림막 앞에 붙는다. 그리드는 종류를 묻지 않고 같은 목록에서 만든다(LightGrid).
        pScene->getObjectManager()->collectSubsystemLights( SceneLightPhase::Particles, outList );

        // 라이트 프로브 볼륨은 3D 라이트 · 파티클 라이트 뒤에 붙는다. 쓸 수 있는 베이크가 없는 볼륨(베이크하지 않음 · 모양이 다름)은 넣지 않는다 —
        // 그곳은 볼륨이 없는 곳과 같다(이유는 볼륨이 읽을 때 남긴다).
        if ( pOutProbeElement != nullptr )
        {
            for ( const LightProbeVolumeComponent* pVolume : registry.getAll<LightProbeVolumeComponent>() )
            {
                if ( pVolume == nullptr || pVolume->isActiveInHierarchy() == false )
                    continue;
                if ( pVolume->isRealtime() )
                {
                    // 실시간 볼륨은 베이크를 보지 않는다. 요청 목록을 받지 않는 경로(미리보기)는 갱신을 돌리지 못하므로 넣지 않는다 — 그곳은 볼륨이 없는 곳과 같다.
                    if ( pOutListRealtimeProbe != nullptr )
                        GPULightBufferInternal::appendRealtimeVolume( *pScene, *pScene->getObjectManager(), *pVolume, outList, *pOutProbeElement, *pOutListRealtimeProbe );
                    continue;
                }
                const LightProbeGrid* pGrid = pVolume->findProbeData();
                if ( pGrid != nullptr )
                    outList.push_back( GPULightBufferInternal::makeProbeVolumeElement( *pVolume, *pGrid, *pOutProbeElement ) );
            }
            // 반사 프로브는 볼륨 뒤에 붙는다. 쓸 수 있는 베이크가 없는 프로브(베이크하지 않음 · 옮긴 뒤 다시 베이크하지 않음)는 넣지 않는다.
            for ( const ReflectionProbeComponent* pProbe : registry.getAll<ReflectionProbeComponent>() )
            {
                const ReflectionProbeAsset* pData = ( pProbe != nullptr && pProbe->isActiveInHierarchy() ) ? pProbe->findProbeData() : nullptr;
                if ( pData != nullptr )
                    outList.push_back( GPULightBufferInternal::makeReflectionProbeElement( *pProbe, *pData, *pOutProbeElement ) );
            }
            // 스카이 라이트는 묶음 끝에 붙는다 — 라이트 원소가 아니라서 목록 · 그리드 · 상한 고르기에 들지 않는다.
            if ( pSkyLight != nullptr )
                pOutProbeElement->appendSkyLight( *pSkyLight );
            pOutProbeElement->finish();
        }

        // 2D 그림자 가림막 세그먼트는 빛 뒤에 붙는다. 상한을 넘으면 뷰에 닿는 빛보다 가림막이 먼저 빠진다(`cullLightsToLimit` 의 중요도 0, lighting_2d.hlsli).
        pScene->getObjectManager()->collectSubsystemLights( SceneLightPhase::ShadowOccluders, outList );
    }

    template <>
    struct GPULightBuffer::ProducerInfo::Of<LightGridProducer::None>
    {
        static constexpr bool kCompute = false;

        static void                       updateGrid( GPULightBuffer&, const RHIUploadPhase&, const vector<float4x4>& ) {}
        static const RHIStructuredBuffer* findGridBuffer( const GPULightBuffer& ) { return nullptr; }
    };

    /** @brief CPU 생산자 — 뷰마다 `LightGrid` 를 채워 단어를 이어 붙여 올립니다. */
    template <>
    struct GPULightBuffer::ProducerInfo::Of<LightGridProducer::CPU>
    {
        static constexpr bool kCompute = false;

        static const RHIStructuredBuffer* findGridBuffer( const GPULightBuffer& self ) { return &self._cpuGridBuffer; }

        static void updateGrid( GPULightBuffer& self, const RHIUploadPhase& phase, const vector<float4x4>& listGridViewProj )
        {
            IRHIDevice* const pDevice = &phase.getDevice();
            // 뷰마다 그리드 하나 — 셰이더는 PassCB g_SwLightGridBase(지금 뷰의 첫 단어)로 찾는다.
            self._listGridWordScratch.clear();
            if ( self._listGrid.size() < listGridViewProj.size() )
                self._listGrid.resize( listGridViewProj.size() );
            for ( uint32 viewIndex = 0; viewIndex < static_cast<uint32>( listGridViewProj.size() ); ++viewIndex )
            {
                LightGrid& grid = self._listGrid[viewIndex];
                // 이번 프레임 라이트는 올린 뒤 _listUploadedLight 에 있다(uploadChangedLights 가 _listUploadScratch 와 바꾼다) — 사본을 읽으면 지난 프레임(첫 프레임은 빈 배열)이었다.
                SW_ASSERT( self._listUploadedLight.size() >= self._cpuCount );
                if ( grid.populate( listGridViewProj[viewIndex], self._listUploadedLight.data(), self._cpuCount ) == false )
                {
                    GPULightBufferInternal::reportGridFailure( "has no usable projection (near/far plane)", viewIndex );
                    continue;
                }
                self._listGridBase[viewIndex] = static_cast<uint32>( self._listGridWordScratch.size() );
                self._listGridWordScratch.insert( self._listGridWordScratch.end(), grid.getWords().begin(), grid.getWords().end() );
            }
            if ( self._listGridWordScratch.empty() )
                return;

            const uint32 wordCount = static_cast<uint32>( self._listGridWordScratch.size() );
            if ( self._cpuGridBuffer.ensureCapacity( pDevice, static_cast<uint32>( sizeof( uint32 ) ), wordCount, kRHIStructuredReadUsage, true, false, nullptr ) == false )
            {
                GPULightBufferInternal::reportGridFailure( "could not allocate the CPU grid buffer", 0 );
                self._listGridBase.assign( listGridViewProj.size(), constant::InvalidIndex::kUint32 );
                return;
            }
            (void)self._cpuGridBuffer.upload( phase, self._listGridWordScratch.data(), wordCount * static_cast<uint32>( sizeof( uint32 ) ) ); // 프레임마다 통째로 올린다
            self._gridProducer = LightGridProducer::CPU;
        }
    };

    /** @brief GPU 생산자 — 뷰마다 뷰 정보를 올리고 그리드 버퍼를 잡습니다. */
    template <>
    struct GPULightBuffer::ProducerInfo::Of<LightGridProducer::GPU>
    {
        static constexpr bool kCompute = true;

        static const RHIStructuredBuffer* findGridBuffer( const GPULightBuffer& self ) { return &self._gpuGridBuffer; }

        static void updateGrid( GPULightBuffer& self, const RHIUploadPhase& phase, const vector<float4x4>& listGridViewProj )
        {
            IRHIDevice* const pDevice = &phase.getDevice();
            namespace grid            = shaderslot::lightgrid;
            // 뷰 정보(binding_slots.hlsli 10 절): 행 넷 · (가까운 면 w, 조각 배율, 원근, 0) · asuint(라이트 수, 그리드 첫 단어, 0, 0). 그룹 번호가 곧 이 목록의 번호다.
            // 뷰-투영이 깨진 뷰는 목록에서 뺀다 — 그 뷰는 그리드 없이 그린다.
            self._listGridViewScratch.clear();
            uint32 gridViewCount = 0;
            for ( uint32 viewIndex = 0; viewIndex < static_cast<uint32>( listGridViewProj.size() ); ++viewIndex )
            {
                LightGrid::Slicing slicing{};
                const float4x4&    viewProj = listGridViewProj[viewIndex];
                if ( LightGrid::tryComputeSlicing( viewProj, slicing ) == false )
                {
                    GPULightBufferInternal::reportGridFailure( "has no usable projection (near/far plane)", viewIndex );
                    continue;
                }
                const uint32 gridBase = gridViewCount * grid::kGPUWordsPerView;
                const uint32 arrCount[4]{ self._count, gridBase, 0u, 0u };
                float4       counts{};
                Memory::copy( &counts, arrCount, sizeof( counts ) );
                for ( uint32 rowIndex = 0; rowIndex < 4; ++rowIndex )
                {
                    self._listGridViewScratch.push_back( viewProj.getRow( rowIndex ) );
                }
                self._listGridViewScratch.push_back( float4{ slicing._nearDepth, slicing._sliceScale, slicing._bPerspective == SW_TRUE ? 1.0f : 0.0f, 0.0f } );
                self._listGridViewScratch.push_back( counts );
                self._listGridBase[viewIndex] = gridBase;
                ++gridViewCount;
            }
            static_assert( grid::kGPUViewFloat4Count == 6, "뷰 정보의 float4 수가 위의 push_back 수와 같아야 한다" );
            if ( gridViewCount == 0 )
                return;

            const uint32 viewCount  = static_cast<uint32>( self._listGridViewScratch.size() );
            const bool   bViewReady = self._gpuGridViewBuffer.ensureCapacity( pDevice, static_cast<uint32>( sizeof( float4 ) ), viewCount, kRHIStructuredReadUsage, true, false, nullptr );
            const bool   bGridReady = self._gpuGridBuffer.ensureCapacity( pDevice, static_cast<uint32>( sizeof( uint32 ) ), gridViewCount * grid::kGPUWordsPerView, kRHIStructuredReadWriteUsage, true, true, nullptr );
            if ( bViewReady == false || bGridReady == false )
            {
                GPULightBufferInternal::reportGridFailure( "could not allocate the GPU grid buffers (UAV)", 0 );
                self._listGridBase.assign( listGridViewProj.size(), constant::InvalidIndex::kUint32 );
                return;
            }
            (void)self._gpuGridViewBuffer.upload( phase, self._listGridViewScratch.data(), viewCount * static_cast<uint32>( sizeof( float4 ) ) ); // 프레임마다 통째로 올린다
            self._gpuGridViewCount = gridViewCount;
            self._gridProducer     = LightGridProducer::GPU;
        }
    };

    const GPULightBuffer::ProducerInfo& GPULightBuffer::getProducerInfo( LightGridProducer producer )
    {
        static constexpr auto kArrProducer = EnumArray<LightGridProducer, ProducerInfo>::makeEach( []( auto key )
        {
            using Producer = ProducerInfo::Of<decltype( key )::value>;
            return ProducerInfo{ &Producer::updateGrid, &Producer::findGridBuffer, Producer::kCompute };
        } );
        return kArrProducer[producer];
    }

    bool GPULightBuffer::isComputeProducer( LightGridProducer producer )
    { return getProducerInfo( producer )._bCompute; }

    void GPULightBuffer::populate( const vector<GPULight>& listLight, const vector<GPULight>& listShadowTileElement, const vector<GPULight>& listMaskVolumeElement,
                                   const shared_ptr<const LightProbeElements>& pListProbeElement, bool bProbeWritable )
    {
        _bProbeWritable = bProbeWritable ? SW_TRUE : SW_FALSE;
        // 상한(GPU 구간을 뺀 몫)은 GPU 구간 수를 아는 update 가 맞춘다.
        _listLightScratch.assign( listLight.begin(), listLight.end() );
        _listSourceToUploaded.clear();
        _listTileScratch.assign( listShadowTileElement.begin(), listShadowTileElement.end() );
        _listMaskScratch.assign( listMaskVolumeElement.begin(), listMaskVolumeElement.end() );
        _pListProbeElement = pListProbeElement;
    }

    void GPULightBuffer::update( const RHIUploadPhase& phase, const vector<float4x4>& listGridViewProj, LightGridProducer producer, uint32 requestedGPULightSlotCount )
    {
        _listGridBase.assign( listGridViewProj.size(), constant::InvalidIndex::kUint32 );
        _gpuGridViewCount  = 0;
        _gridProducer      = LightGridProducer::None;
        _probeElementCount = 0;
        _maskVolumeCount   = 0;

        // CPU 라이트와 GPU 구간이 프레임 상한을 나눠 쓴다. 넘치면 CPU 라이트를 뷰 컬링 · 중요도로 골라 줄인다(GPU 구간은 방출기가 이미 상한 안에서 요청했다).
        _gpuLightCount = GPULightBufferInternal::selectGPULightSlotCount( producer, requestedGPULightSlotCount );
        // 대신 생산자를 GPU 로 바꾸지 않는다 — 생산자는 진단 정책(`RenderDiagnosticsPolicy::_lightGridProducer`)이 정했다. 요청한 방출기의 빛만 그리지 않는다.
        const bool bRefused = requestedGPULightSlotCount > 0 && _gpuLightCount == 0;
        if ( bRefused )
        {
            SW_LOG_ERROR_ONCE_ID( "GPULightBuffer.GPUParticleLightsSlots", "GPU particle lights (%# slots) need the GPU light grid producer (light culling GPU) - the lights are not drawn",
                                  requestedGPULightSlotCount );
        }
        const uint32 cpuCount = limitCPULightCount( listGridViewProj );
        _cpuCount             = cpuCount;
        _count                = cpuCount + _gpuLightCount;
        // 프로브 버퍼는 라이트 수와 무관하게 올린다 — 스카이 라이트는 라이트 원소 없이 이 버퍼만 쓴다(빛이 하나도 없는 하늘 장면도 하늘빛을 받는다).
        uploadProbeElements( phase );
        if ( _count == 0 && _listMaskScratch.empty() )
        {
            // 버퍼는 그대로 둔다. 라이트가 잠깐 0 이 되는 프레임마다 만들고 지우면 그것이 비용이다.
            // 셰이더는 g_SwLightCount 가 0 이면 라이트를 돌지 않는다(환경광만).
            return;
        }

        if ( uploadLightList( phase, cpuCount ) == false )
            return;

        // 빛 없이 마스크 볼륨만 있는 프레임은 그리드가 할 일이 없다.
        if ( _count == 0 || listGridViewProj.empty() )
            return;
        getProducerInfo( producer )._pUpdateGrid( *this, phase, listGridViewProj );
    }

    uint32 GPULightBuffer::limitCPULightCount( const vector<float4x4>& listViewProj )
    {
        const uint32 cpuLimit = shaderslot::kMaxFrameLight - _gpuLightCount;
        // 이미 줄인 목록(같은 프레임에 update 를 다시 불렀다)은 넘지 않으므로 번호 표를 그대로 둔다 — 표는 populate 가 비운다.
        if ( _listLightScratch.size() <= cpuLimit )
            return static_cast<uint32>( _listLightScratch.size() );
        SW_LOG_WARNING_ONCE_ID( "GPULightBuffer.LightCountExceedsLimit", "The light count %# exceeds the limit (%#, excluding %# GPU slots) - lights outside the views and the least important are dropped.",
                                static_cast<uint64>( _listLightScratch.size() ), shaderslot::kMaxFrameLight, _gpuLightCount );
        return cullLightsToLimit( _listLightScratch, cpuLimit, listViewProj, _listSourceToUploaded, _cullScratch );
    }

    uint32 GPULightBuffer::cullLightsToLimit( vector<GPULight>& inoutListLight, uint32 limit, const vector<float4x4>& listViewProj, vector<uint32>& outListSourceToKept, LightCullScratch& inoutScratch )
    {
        outListSourceToKept.clear();
        const uint32 sourceCount = static_cast<uint32>( inoutListLight.size() );
        if ( sourceCount <= limit )
            return sourceCount;

        // 늘 남는 원소(방향광 · 전역 2D 빛)와 빛 다음 차례(2D 가림막)의 값. 빛의 중요도는 0 보다 크다.
        constexpr float32  kAlwaysKept   = 3.0e38f;
        constexpr float32  kAfterLights  = 0.0f;
        constexpr float32  kOutsideViews = -1.0f;
        vector<Frustum>&   listFrustum   = inoutScratch._listFrustum;
        vector<LightUnit>& listUnit      = inoutScratch._listUnit;
        listFrustum.clear();
        listUnit.clear();
        for ( const float4x4& viewProj : listViewProj )
        {
            listFrustum.push_back( Frustum::fromViewProjection( viewProj ) );
        }

        for ( uint32 first = 0; first < sourceCount; )
        {
            uint32 end = first + 1u;
            while ( end < sourceCount )
            {
                const uint32 tailType = inoutListLight[end].getLightType();
                if ( tailType != shaderslot::kLightTypeFreeform2DEdge && tailType != shaderslot::kLightTypeExtension )
                    break;
                ++end;
            }
            const GPULight& head      = inoutListLight[first];
            const uint32    lightType = head.getLightType();
            float32         importance{ kAfterLights };
            const bool      bLightHead = lightType != shaderslot::kLightTypeShadow2D && lightType != shaderslot::kLightTypeFreeform2DEdge && lightType != shaderslot::kLightTypeExtension;
            if ( lightType == shaderslot::kLightTypeDirectional || lightType == shaderslot::kLightTypeGlobal2D )
            {
                importance = kAlwaysKept;
            }
            else if ( bLightHead )
            {
                const float3  center{ head._positionRadius._x, head._positionRadius._y, head._positionRadius._z };
                const float32 radius = MathUtil::max( head._positionRadius._w, 0.0f );
                const bool    bProbe = lightType == shaderslot::kLightTypeProbeVolume || lightType == shaderslot::kLightTypeReflectionProbe;
                const float32 power  = bProbe ? 1.0f : MathUtil::max( head._colorIntensity._w, 0.0f ) * MathUtil::max( head._colorIntensity._x, MathUtil::max( head._colorIntensity._y, head._colorIntensity._z ) );
                // 카메라 깊이 하한은 그림자 칸 우선순위와 같은 식이다 — 카메라가 빛 구 안이면 값이 끝없이 커지지 않는다.
                const float32 minimum = MathUtil::max( radius * FrameShadowData::kLocalPriorityMinDepthFraction, MathUtil::kEpsilon );
                // 뷰가 없으면 깊이 1 이라 세기 × 반경이다. 있으면 닿는 뷰 가운데 가장 가까운 깊이(클립 w: 원근에서 뷰 깊이, 직교에서 1)로 화면 크기를 어림한다.
                float32 depth = listFrustum.empty() ? 1.0f : -1.0f;
                for ( uint32 viewIndex = 0; viewIndex < static_cast<uint32>( listFrustum.size() ); ++viewIndex )
                {
                    if ( listFrustum[viewIndex].overlapsSphere( center, radius ) == false )
                        continue;
                    const float32 viewDepth = MathUtil::max( float4::transform( float4{ center._x, center._y, center._z, 1.0f }, listViewProj[viewIndex] )._w, minimum );
                    depth                   = depth < 0.0f ? viewDepth : MathUtil::min( depth, viewDepth );
                }
                // 세기가 0 인 빛도 가림막(0)보다 앞이 되도록 아주 작은 값을 더한다.
                importance = depth < 0.0f ? kOutsideViews : MathUtil::kEpsilon + power * radius / depth;
            }
            listUnit.push_back( LightUnit{ importance, first, end - first } );
            first = end;
        }

        // 중요도 순서로 자리가 남는 단위만 고른다(크기가 커서 안 들어가는 단위 뒤의 작은 단위는 아직 들어간다). 같은 값은 목록 순서다.
        vector<uint32>& listOrder = inoutScratch._listOrder;
        listOrder.resize( listUnit.size() );
        for ( uint32 unitIndex = 0; unitIndex < static_cast<uint32>( listUnit.size() ); ++unitIndex )
        {
            listOrder[unitIndex] = unitIndex;
        }
        VectorUtil::sort<SortStability::Stable>( listOrder, [&listUnit]( uint32 first, uint32 second )
        { return listUnit[first]._importance > listUnit[second]._importance; } );
        vector<uint8>& listKept = inoutScratch._listKept;
        listKept.assign( listUnit.size(), SW_FALSE );
        uint32 keptCount = 0;
        for ( const uint32 unitIndex : listOrder )
        {
            const LightUnit& unit = listUnit[unitIndex];
            if ( unit._importance < 0.0f || keptCount + unit._count > limit )
                continue;
            listKept[unitIndex] = SW_TRUE;
            keptCount += unit._count;
        }

        // 남은 단위를 원래 순서로 앞으로 당긴다(종류별 순서인 빛 · 프로브 · 가림막을 셰이더가 그대로 본다).
        outListSourceToKept.assign( sourceCount, constant::InvalidIndex::kUint32 );
        uint32 writeIndex = 0;
        for ( uint32 unitIndex = 0; unitIndex < static_cast<uint32>( listUnit.size() ); ++unitIndex )
        {
            if ( listKept[unitIndex] == SW_FALSE )
                continue;
            const LightUnit& unit      = listUnit[unitIndex];
            const uint32     headIndex = writeIndex;
            for ( uint32 offset = 0; offset < unit._count; ++offset )
            {
                outListSourceToKept[unit._first + offset] = writeIndex;
                inoutListLight[writeIndex++]              = inoutListLight[unit._first + offset];
            }
            // 확장 원소 번호는 목록 자리다. 단위를 당기면 머리 바로 뒤 자리로 다시 적는다.
            if ( GPULightExtension::hasLink( inoutListLight[headIndex] ) )
                GPULightExtension::linkHead( inoutListLight[headIndex], headIndex + 1u );
        }
        inoutListLight.resize( writeIndex );
        return writeIndex;
    }

    uint32 GPULightBuffer::findUploadedLightIndex( uint32 sourceIndex ) const
    {
        // 표가 비었으면 이번 목록은 상한 안이다(또는 아직 update 전이다) — 번호가 그대로다.
        if ( _listSourceToUploaded.empty() )
            return sourceIndex;
        return sourceIndex < _listSourceToUploaded.size() ? _listSourceToUploaded[sourceIndex] : constant::InvalidIndex::kUint32;
    }

    bool GPULightBuffer::uploadLightList( const RHIUploadPhase& phase, uint32 cpuCount )
    {
        IRHIDevice* const pDevice = &phase.getDevice();
        // 업로드 목록: [CPU 라이트][GPU 구간: 죽은 라이트][그림자 타일][마스크 볼륨]. 점광과 스폿 그림자 타일 원소는 구간 뒤에 붙는다. 셰이더는 g_SwLightCount(= 둘의 합) + 라이트의
        // params.w 로 찾는다. 죽은 라이트는 반경 0 의 점광이라 그리드에 들지 않는다(light_grid.hlsl classifyLight) — 컴퓨트가 이번 프레임에 쓰지 못한 슬롯이 낡은 값으로 남지 않는다.
        // 마스크 볼륨은 빛 루프 밖이라 PassCB g_SwMaskVolumeFirst · g_SwMaskVolumeCount 로만 찾는다.
        _listUploadScratch.assign( _listLightScratch.begin(), _listLightScratch.begin() + cpuCount );
        GPULight deadLight{};
        deadLight._directionType = float4{ 0.0f, 0.0f, 0.0f, static_cast<float32>( shaderslot::kLightTypePoint ) };
        for ( uint32 gpuSlot = 0; gpuSlot < _gpuLightCount; ++gpuSlot )
        {
            _listUploadScratch.push_back( deadLight );
        }
        _listUploadScratch.insert( _listUploadScratch.end(), _listTileScratch.begin(), _listTileScratch.end() );
        const uint32 maskFirst = static_cast<uint32>( _listUploadScratch.size() );
        _listUploadScratch.insert( _listUploadScratch.end(), _listMaskScratch.begin(), _listMaskScratch.end() );

        const uint32 totalCount = static_cast<uint32>( _listUploadScratch.size() );
        bool         bDeniedNow = false;
        const bool   bReady     = GPULightBufferInternal::tryEnsureCapacityPreferUAV( pDevice, _buffer, static_cast<uint32>( sizeof( GPULight ) ), totalCount, _gpuLightCount > 0, _bUAVDenied, bDeniedNow );
        if ( bDeniedNow )
            SW_LOG_ERROR_ID( "GPULightBuffer.LightBufferNoUAV", "Light buffer has no UAV - GPU particle lights stay dead" );
        if ( bReady == false )
        {
            _count         = 0;
            _cpuCount      = 0;
            _gpuLightCount = 0;
            return false;
        }
        uploadChangedLights( phase, cpuCount );
        _maskVolumeFirst = maskFirst;
        _maskVolumeCount = static_cast<uint32>( _listMaskScratch.size() );
        return true;
    }

    void GPULightBuffer::uploadChangedLights( const RHIUploadPhase& phase, uint32 cpuCount )
    {
        // 바뀐 구간만 올린다(인스턴스 버퍼와 같다). 통째로 올리는 때: 버퍼가 새것이거나 구간 배치([CPU][GPU 구간][타일])가 바뀌었을 때 — 같은 칸이 다른 원소가 된다.
        // GPU 구간은 컴퓨트(파티클 라이트)가 프레임마다 덮어써서 지난 내용과 견줄 수 없다 — 죽은 라이트로 늘 다시 깐다(쓰지 못한 슬롯이 낡은 값으로 남지 않게).
        constexpr uint32        kStride          = static_cast<uint32>( sizeof( GPULight ) );
        const uint32            totalCount       = static_cast<uint32>( _listUploadScratch.size() );
        const bool              bLayoutUnchanged = _buffer.isValid() && _uploadedLightBufferGeneration == _buffer._generation && _uploadedCPUCount == cpuCount && _uploadedGPULightCount == _gpuLightCount &&
                                                   _listUploadedLight.size() == totalCount;
        [[maybe_unused]] uint32 uploadedBytes    = 0;
        RHISubmitResult         result           = RHISubmitResult::Accepted;
        if ( bLayoutUnchanged == false )
        {
            result        = _buffer.upload( phase, _listUploadScratch.data(), totalCount * kStride );
            uploadedBytes = totalCount * kStride;
        }
        else
        {
            // 죽은 라이트 칸은 두 배열에서 같은 값이라 비교가 고르지 않는다 — 겹치지 않는 조각으로 따로 더한다.
            const RHIBufferCopyRegion deadLights{ cpuCount * kStride, cpuCount * kStride, _gpuLightCount * kStride };
            result = _buffer.uploadChangedRegions( phase, _listUploadedLight.data(), static_cast<uint32>( _listUploadedLight.size() ), _listUploadScratch.data(), totalCount, &deadLights,
                                                   _listScratchRegion, uploadedBytes );
        }
        SW_PROFILE_COUNT( "RT.Light.uploadBytes", uploadedBytes );
        _listUploadedLight.swap( _listUploadScratch );
        // 못 올렸으면 올린 버퍼 세대를 잊는다. 다음 프레임이 통째로 다시 낸다.
        _uploadedLightBufferGeneration = result == RHISubmitResult::Accepted ? _buffer._generation : 0;
        _uploadedCPUCount              = cpuCount;
        _uploadedGPULightCount         = _gpuLightCount;
    }

    void GPULightBuffer::uploadProbeElements( const RHIUploadPhase& phase )
    {
        IRHIDevice* const pDevice = &phase.getDevice();
        // 라이트 프로브 SH9(t13). 볼륨 원소가 라이트 목록에 있으면 그 프로브들이 여기 있다 — 못 올리면 볼륨 원소가 빈 버퍼를 가리키므로 오류로 남긴다.
        if ( _pListProbeElement == nullptr || _pListProbeElement->_listElement.empty() )
            return;

        const vector<float4>&              listProbeElement  = _pListProbeElement->_listElement;
        const vector<ReflectionFilterJob>& listFilterJob     = _pListProbeElement->_listFilterJob;
        const uint32                       probeElementCount = static_cast<uint32>( listProbeElement.size() );
        const uint32                       probeStride       = static_cast<uint32>( sizeof( float4 ) );
        // 실시간 볼륨이 있으면 프로브 갱신 컴퓨트가 이 버퍼를 쓴다 — UAV 가 있는 버퍼로 잡는다(UAV 없이 잡혀 있던 버퍼는 다시 잡는다. 백엔드가 거절한 버퍼는 한 번만 다시 해 본다).
        const bool bWritable = _bProbeWritable == SW_TRUE;
        // 컴퓨트가 쓰지 않는 버퍼에 이미 같은 묶음이 들어 있으면 올리지 않는다(베이크 프로브만 있는 씬은 내용이 바뀔 때만 올린다).
        // 컴퓨트가 쓰는 프레임은 예전처럼 올린다 — 0 자리를 다시 까는 흐름을 바꾸지 않는다.
        const bool bSameElements = bWritable == false && _pListUploadedProbeElement == _pListProbeElement;
        const bool bSameBuffer   = _probeBuffer.isValid() && _uploadedProbeBufferGeneration == _probeBuffer._generation;
        if ( bSameElements && bSameBuffer )
        {
            _probeElementCount = probeElementCount;
            return;
        }
        // 컴퓨트가 쓰지 않는 버퍼는 지난 묶음과 견주어 바뀐 구간만 올린다(같은 버퍼 · 같은 원소 수일 때). 컴퓨트가 쓰는 버퍼는 GPU 가 덮어써 견줄 수 없다.
        // 거르기 일이 있는 묶음은 일이 같을 때만 견준다 — GPU 가 쓴 거친 단계는 두 묶음에서 모두 0 이라 구간에 들지 않고, 바뀐 원본으로 다시 거른다.
        const bool bComparable = bWritable == false && _pListUploadedProbeElement != nullptr && bSameBuffer && _pListUploadedProbeElement->_listElement.size() == listProbeElement.size() &&
                                 _pListUploadedProbeElement->_listFilterJob == listFilterJob;
        if ( bComparable )
        {
            [[maybe_unused]] uint32 uploadedBytes = 0;
            const RHISubmitResult   result        = _probeBuffer.uploadChangedRegions( phase, _pListUploadedProbeElement->_listElement.data(), probeElementCount, listProbeElement.data(), probeElementCount,
                                                                                       nullptr, _listScratchRegion, uploadedBytes );
            SW_PROFILE_COUNT( "RT.LightProbe.uploadBytes", uploadedBytes );
            _probeElementCount = probeElementCount;
            rememberUploadedProbeElements( result == RHISubmitResult::Accepted );
            return;
        }
        rememberUploadedProbeElements( false );
        SW_PROFILE_COUNT( "RT.LightProbe.uploadBytes", probeElementCount * probeStride );
        bool       bDeniedNow = false;
        const bool bReady     = GPULightBufferInternal::tryEnsureCapacityPreferUAV( pDevice, _probeBuffer, probeStride, probeElementCount, bWritable || listFilterJob.empty() == false, _bProbeUAVDenied, bDeniedNow );
        if ( bDeniedNow )
            SW_LOG_ERROR_ID( "GPULightBuffer.LightProbeBufferNo", "Light probe buffer has no UAV - realtime probe volumes and rough reflections of the sky and realtime reflection probes stay black" );
        if ( bReady )
        {
            const bool bElementsUploaded = _probeBuffer.upload( phase, listProbeElement.data(), probeElementCount * probeStride ) == RHISubmitResult::Accepted;
            _probeElementCount           = probeElementCount;
            rememberUploadedProbeElements( bElementsUploaded && uploadFilterJobs( phase, listFilterJob ) );
            _uploadedProbeBufferGeneration = _probeBuffer._generation;
        }
        else
        {
            SW_LOG_ERROR_ID( "GPULightBuffer.LightProbeBufferElements", "Light probe buffer (%# elements) could not be allocated - probe volumes give no indirect light this frame", probeElementCount );
        }
    }

    bool GPULightBuffer::uploadFilterJobs( const RHIUploadPhase& phase, const vector<ReflectionFilterJob>& listJob )
    {
        if ( listJob.empty() )
            return true;
        const uint32 stride = static_cast<uint32>( sizeof( float4 ) );
        const uint32 count  = static_cast<uint32>( listJob.size() ) * SW_REFLECTION_FILTER_JOB_FLOAT4_COUNT;
        if ( _filterJobBuffer.ensureCapacity( &phase.getDevice(), stride, count, kRHIStructuredReadUsage, true, false, nullptr ) == false )
        {
            SW_LOG_ERROR_ONCE_ID( "GPULightBuffer.ReflectionFilterJobs", "반사 거르기 일 버퍼(%# 개)를 만들지 못했습니다 - 하늘과 실시간 반사 프로브의 거친 반사가 검게 남습니다", static_cast<uint32>( listJob.size() ) );
            return false;
        }
        return _filterJobBuffer.upload( phase, listJob.data(), count * stride ) == RHISubmitResult::Accepted;
    }

    void GPULightBuffer::rememberUploadedProbeElements( bool bUploaded )
    {
        const bool bHasFilterJob  = bUploaded && _pListProbeElement->_listFilterJob.empty() == false;
        _bReflectionFilterPending = bHasFilterJob ? SW_TRUE : SW_FALSE;
        // 실시간 볼륨의 갱신이 쓰는 버퍼는 내용이 묶음과 달라져 견줄 수 없다 — 기억하지 않는다.
        if ( bUploaded && _bProbeWritable == SW_FALSE )
            _pListUploadedProbeElement = _pListProbeElement;
        else
            _pListUploadedProbeElement.reset();
    }

    void GPULightBuffer::dispatchReflectionFilter( IRHIPassCommandList& cmd, const ComputePipeline& pipeline )
    {
        if ( pipeline.isValid() == false || hasPendingReflectionFilter() == false )
            return;
        // 디스패치 하나가 모든 일을 돈다(z = 일). 크기는 가장 큰 일이고 작은 일의 남는 스레드는 셰이더가 바로 끝낸다.
        const vector<ReflectionFilterJob>& listJob   = _pListProbeElement->_listFilterJob;
        uint32                             columnMax = 0;
        uint32                             rowMax    = 0;
        for ( const ReflectionFilterJob& job : listJob )
        {
            columnMax = MathUtil::max( columnMax, job._resolution );
            rowMax    = MathUtil::max( rowMax, job._resolution * ( job._levelCount - 1u ) );
        }
        ComputeShaderParameters<ReflectionFilterShader> parameters;
        parameters._jobs   = _filterJobBuffer._srv;
        parameters._output = getProbeUAV();
        if ( parameters.apply( cmd, pipeline ) == false )
            return;
        cmd.dispatchThreads( columnMax, rowMax, static_cast<uint32>( listJob.size() ) );
        _bReflectionFilterPending = SW_FALSE;
    }

    const RHIStructuredBuffer* GPULightBuffer::findProbeBuffer() const
    {
        const bool bReady = _probeElementCount > 0 && _probeBuffer._buffer != nullptr && _probeBuffer._srv != kInvalidDescriptorIndex;
        return bReady ? &_probeBuffer : nullptr;
    }

    const RHIStructuredBuffer* GPULightBuffer::findGridBuffer() const
    {
        return getProducerInfo( _gridProducer )._pFindGridBuffer( *this );
    }

    void GPULightBuffer::release( IRHIDevice* pDevice )
    {
        _buffer.release( pDevice );
        _cpuGridBuffer.release( pDevice );
        _gpuGridBuffer.release( pDevice );
        _gpuGridViewBuffer.release( pDevice );
        _probeBuffer.release( pDevice );
        _filterJobBuffer.release( pDevice );
        _pListUploadedProbeElement.reset();
        _bReflectionFilterPending = SW_FALSE;
        _probeElementCount        = 0;
        _count                    = 0;
        _cpuCount                 = 0;
        _gpuLightCount            = 0;
        _maskVolumeCount          = 0;
        _bUAVDenied               = SW_FALSE;
        _bProbeUAVDenied          = SW_FALSE; // 거절은 그 장치의 답이다 — 장치를 바꾸면 다시 해 본다
        _gpuGridViewCount         = 0;
        _gridProducer             = LightGridProducer::None;
        _listGridBase.clear();
    }
} // namespace sw
