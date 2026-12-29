#include "pch.h"

#include "Engine/Rendering/VFX/SceneVFXProviderSubsystem.h"

#include "Core/Registry/RegistrationList.h"

#include "Engine/Rendering/VFX/VFXComponent.h"
#include "Engine/Rendering/VFX/VFXEffectDef.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"
#include "Engine/World/Object/GameObject/Registry/ComponentRegistry.h"
#include "Engine/World/Object/GameObject/Subsystem/SceneSubsystemRegistry.h"

namespace sw
{
    SW_SCENE_SUBSYSTEM( SceneVFXProviderSubsystem, FlushEnd, SceneFrameAccess::make( SceneFrameAccess::DataTypeSet{}, SceneFrameAccess::DataTypeSet{}, SceneFrameAccess::DataTypeSet{ SceneDataType::Structure, SceneDataType::Transform } ) )

    SceneVFXProviderSubsystem::SceneVFXProviderSubsystem( GameObjectManager& manager )
        : _manager{ manager }
    {
    }

    void SceneVFXProviderSubsystem::contributeLights( const SceneLightPhase phase, vector<GPULight>& inoutList ) const
    {
        if ( phase != SceneLightPhase::Particles )
            return;
        // 파티클 라이트(점광, 그림자 없음)는 라이트 컴포넌트 뒤 · 2D 가림막 앞에 붙는다. 그리드는 종류를 묻지 않고 같은 목록에서 만든다(LightGrid).
        for ( const VFXComponent* pVFX : _manager.getComponentRegistry().getAll<VFXComponent>() )
        {
            if ( pVFX != nullptr && pVFX->isPendingDestroy() == false )
                pVFX->appendGPULights( inoutList );
        }
    }

    void SceneVFXProviderSubsystem::contributeParticles( ISceneParticleSink& sink ) const
    {
        for ( const VFXComponent* pVFX : _manager.getComponentRegistry().getAll<VFXComponent>() )
        {
            const bool bHidden = pVFX->isPendingDestroy() || pVFX->isActiveInHierarchy() == false;
            if ( bHidden )
                continue;
            const float3 position = pVFX->getWorldPosition();
            for ( uint32 emitterIndex = 0; emitterIndex < pVFX->getEmitterCount(); ++emitterIndex )
            {
                // 메시 방출기는 메시 인스턴스 배치로 메시 경로를 탄다(`VFXComponent`). 띠는 이웃 둘이 있어야 한 마디다.
                // GPU 방출기는 입자 수를 GT 가 모른다 — 재생 중이면 싣고, 그릴 입자 수(띠는 마디 수)는 컴퓨트가 간접 인자에 쓴다.
                const VFXEmitterDef&        def      = pVFX->getEmitterDef( emitterIndex );
                const float4x4              world    = pVFX->getEmitterWorldMatrix( emitterIndex );
                const bool                  bRibbon  = def._renderMode == VFXRenderMode::Ribbon;
                const bool                  bGPU     = pVFX->getEmitterSimulationTarget( emitterIndex ) == ProcessorType::GPU;
                const VFXGPUEmitterRequest* pRequest = bGPU ? pVFX->findEmitterGPURequest( emitterIndex ) : nullptr;
                if ( def._renderMode == VFXRenderMode::Mesh )
                {
                    // GPU 메시 방출기는 그리기가 아니라 인스턴스 칸 목록을 싣는다 — 컴퓨트가 그 칸에 쓰고 메시 경로가 그린다. 재생 중이 아니거나 배치가 없으면 싣지 않는다.
                    const MeshInstanceBatch* pBatch = bGPU ? pVFX->findEmitterMeshBatch( emitterIndex ) : nullptr;
                    if ( pRequest != nullptr && pBatch != nullptr )
                        sink.addGPUMeshEmitter( *pRequest, *pBatch, world, pVFX->getEmitterMeshRadius( emitterIndex ) );
                    continue;
                }
                ISceneParticleSink::BatchDesc desc{};
                desc._world        = world;
                desc._sortPosition = position;
                desc._texturePath  = pVFX->getEmitterTexturePath( emitterIndex );
                desc._bAdditive    = def._blendMode == VFXBlendMode::Additive ? SW_TRUE : SW_FALSE;
                desc._bRibbon      = bRibbon ? SW_TRUE : SW_FALSE;
                desc._sortMode     = def._sortMode;
                desc._sprite       = def._sprite;
                desc._renderFlags  = pVFX->getRenderFlags();
                if ( bGPU )
                {
                    if ( pRequest != nullptr )
                        sink.addGPUParticles( *pRequest, desc );
                    continue;
                }
                const shared_ptr<const vector<GPUParticle>>& pListParticle = pVFX->getEmitterParticles( emitterIndex );
                const size_t                                 minParticles  = bRibbon ? 2u : 1u;
                if ( pListParticle != nullptr && pListParticle->size() >= minParticles )
                    sink.addCPUParticles( pListParticle, desc );
            }
        }
    }
} // namespace sw
