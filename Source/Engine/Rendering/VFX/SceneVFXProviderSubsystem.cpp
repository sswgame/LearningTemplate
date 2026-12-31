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
                // 입자 수는 GT 가 모른다 — 재생 중이면(요청이 있으면) 싣고, 그릴 입자 수(띠는 마디 수)는 컴퓨트가 간접 인자에 쓴다.
                const VFXGPUEmitterRequest* pRequest = pVFX->findEmitterGPURequest( emitterIndex );
                if ( pRequest == nullptr )
                    continue;
                const VFXEmitterDef& def = pVFX->getEmitterDef( emitterIndex );
                if ( def._renderMode == VFXRenderMode::Mesh )
                {
                    // 메시 방출기는 그리기가 아니라 인스턴스 칸 목록을 싣는다 — 컴퓨트가 그 칸에 쓰고 메시 경로가 그린다. 배치가 없으면 싣지 않는다.
                    const MeshInstanceBatch* pBatch = pVFX->findEmitterMeshBatch( emitterIndex );
                    if ( pBatch != nullptr )
                        sink.addGPUMeshEmitter( *pRequest, *pBatch, pVFX->getEmitterWorldMatrix( emitterIndex ), pVFX->getEmitterMeshRadius( emitterIndex ) );
                    continue;
                }
                ISceneParticleSink::BatchDesc desc{};
                desc._world        = pVFX->getEmitterWorldMatrix( emitterIndex );
                desc._sortPosition = position;
                desc._texturePath  = pVFX->getEmitterTexturePath( emitterIndex );
                desc._bAdditive    = def._blendMode == VFXBlendMode::Additive ? SW_TRUE : SW_FALSE;
                desc._bRibbon      = def._renderMode == VFXRenderMode::Ribbon ? SW_TRUE : SW_FALSE;
                desc._sortMode     = def._sortMode;
                desc._sprite       = def._sprite;
                desc._renderFlags  = pVFX->getRenderFlags();
                sink.addGPUParticles( *pRequest, desc );
            }
        }
    }
} // namespace sw
