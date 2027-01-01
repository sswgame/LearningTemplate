/**
 * @file FrameMeshDeformState.cpp
 * @brief 정점 변형 디스패치 상수 버퍼의 생성 · 해제와, 이번 프레임 배치 메시에 맞춘 변형 풀 준비를 구현합니다.
 */
#include "pch.h"

#include "Engine/Rendering/Renderer/Frame/FrameMeshDeformState.h"

#include "Core/Log/Logger.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshRenderData.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHIUploadPhase.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Renderer/Frame/Resource/FramePSOManager.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassTypeInfo.h"
#include "Engine/Rendering/Renderer/Scene/GPUScene.h"
#include "Engine/System/Config/EngineConfig.h"

namespace sw
{
    namespace
    {
        void createDispatchBuffer( RHIConstantBuffer& buffer, IRHIDevice* pDevice, uint32 byteSize, const utf8* pUsage )
        {
            if ( buffer.create( pDevice, byteSize ) == false )
                SW_LOG_ERROR_ID( "FrameRenderer.FailedCreateConstantBuffer", "Failed to create the %# constant buffer - its compute dispatch is skipped", pUsage );
        }
    } // namespace

    void FrameMeshDeformState::createConstantBuffers( IRHIDevice* pDevice )
    {
        createDispatchBuffer( _instanceAnimationCb, pDevice, static_cast<uint32>( sizeof( shadermath::GPUAnimationParams ) ), "instance animation" );
        createDispatchBuffer( _meshMorphCb, pDevice, static_cast<uint32>( sizeof( shadermath::GPUMorphParams ) ), "mesh morph" );
        createDispatchBuffer( _skinPaletteCb, pDevice, static_cast<uint32>( sizeof( shadermath::GPUSkinParams ) ), "skin palette" );
        createDispatchBuffer( _meshSkinCb, pDevice, static_cast<uint32>( sizeof( shadermath::GPUSkinParams ) ), "mesh skin" );
    }

    void FrameMeshDeformState::releaseConstantBuffers( IRHIDevice* pDevice )
    {
        _instanceAnimationCb.release( pDevice );
        _meshMorphCb.release( pDevice );
        _skinPaletteCb.release( pDevice );
        _meshSkinCb.release( pDevice );
    }

    bool FrameMeshDeformState::canRunGPUDeform( const IRHIDevice& device, MeshMorphDiagMode morphDiag )
    {
        // 능력이 없는 백엔드는 풀도 디스패치도 두지 않는다. 진단(ForceOn · SkipDispatch)은 능력을 무시한다.
        return device.getCapabilities()._bGPUMeshMorph != SW_FALSE || morphDiag != MeshMorphDiagMode::Normal;
    }

    bool FrameMeshDeformState::isMeshMorphDiagValid( MeshMorphDiagMode mode )
    {
        // 모든 열거자를 나열한다 — 열거자를 더하면 여기서 컴파일 경고가 난다. 범위 밖 값은 Normal 로 바꾸지 않고 알린다.
        switch ( mode )
        {
            case MeshMorphDiagMode::Normal:
            case MeshMorphDiagMode::ForceOn:
            case MeshMorphDiagMode::SkipDispatch:
            {
                return true;
            }
        }
        SW_LOG_ERROR_ID( "FrameMeshDeformState.MeshMorphDiagModeInvalid", "The frame settings have no mesh morph diagnostic mode for the value %# (Normal, ForceOn or SkipDispatch)", static_cast<uint32>( mode ) );
        return false;
    }

    void FrameMeshDeformState::prepareMorphPool( const RHIUploadPhase& phase, GPUScene& gpuScene, const FramePSOManager& psoManager, MeshMorphDiagMode morphDiag )
    {
        // 백엔드가 못 하면 풀을 만들지도 않는다. 배치의 base 가 kInvalidPoolBase 로 남아 셰이더가
        // 레스트 포즈로 그린다(언리얼의 스킨 캐시 폴백과 같다). 자세한 사연은 RHICapabilities.h 를 참고한다.
        _bDeformDispatchSkipped = SW_FALSE;
        if ( canRunGPUDeform( phase.getDevice(), morphDiag ) == false )
            return;
        // 결과 버퍼를 채우는 패스가 이 파이프라인에 없다(PSO 는 파이프라인이 그 패스를 선언했을 때만 있다 — `FramePSOManager::createPassPSOs`). 능력이 없을 때와 같이 풀을
        // 만들지 않는다(배치는 레스트 포즈로 그린다).
        if ( psoManager.getEnginePSO( "MeshMorph" ) == nullptr && psoManager.getEnginePSO( "MeshSkin" ) == nullptr )
            return;

        // 풀은 배치가 가진 메시에서 만든다. 스냅샷 배치가 소유권을 가지고 있으므로 이 프레임 동안 살아 있다.
        // 스킨드 메시는 스킨 구간(뒤)으로, 모프를 켠 메시는 모프 구간(앞)으로 간다.
        SW_PROFILE_SCOPE( "RT.Deform.preparePool" );
        _listScratchMorphMesh.clear();
        _listScratchSkinMesh.clear();
        _listScratchSkinSlot.clear();
        _listScratchSkinLOD.clear();
        _listScratchSkinOptional.clear();
        _listScratchVertexAnimationMesh.clear();
        _uniqueScratchSeenMesh.clear();
        const vector<GPUMeshBatch>& listBatch = gpuScene.getAllBatches();
        for ( const GPUMeshBatch& batch : listBatch )
        {
            Mesh* pMesh = batch._mesh.get();
            if ( pMesh == nullptr )
                continue;
            // 같은 메시가 여러 배치에 나올 수 있다(불투명, 투명, 뷰). 메시의 분류(VAT · 스킨 · 모프 · 없음)는 하나뿐이므로
            // 처음 본 배치에서만 분류한다. 목록 순서는 처음 나온 순서 그대로라 풀 배치가 예전과 같다.
            if ( _uniqueScratchSeenMesh.insert( pMesh ).second == false )
                continue;
            // 정점 애니메이션(VAT) 메시는 컴퓨트 없이 정점 셰이더가 테이블을 읽는다. 테이블 풀로 간다.
            if ( pMesh->findVertexAnimation() != nullptr )
            {
                _listScratchVertexAnimationMesh.push_back( pMesh );
                continue;
            }
            // 스킨 메시는 칸마다 결과다 — 아래에서 팔레트(칸)로 모은다. 모프를 켠 메시만 메시마다 결과(모프 구간)다.
            if ( pMesh->hasSkin() == false && pMesh->isGPUMorphEnabled() )
                _listScratchMorphMesh.push_back( pMesh );
        }
        collectSkinInstances( gpuScene );
        // 스킨 원본은 렌더 프록시에서 복사한다. 업로드 큐가 만들지 않는 백엔드(WebGPU)는 정점 풀보다 먼저 여기서 만든다(만드는 쪽은 하나다, `GPUScene::updateVertexPool`).
        if ( gpuScene.isEveryMeshCreatedBeforeHandoff() == false )
        {
            for ( Mesh* pMesh : _listScratchSkinMesh )
            {
                (void)pMesh->getRenderData().initRHI( &phase.getDevice() ); // 있으면 그대로다. 실패는 메시가 알리고 풀이 그 메시를 뺀다
            }
        }
        // 중복 제거의 규모다. 배치 수 대비 고유 메시 수를 보면 이 루프가 무엇에 비례하는지 안다.
        SW_PROFILE_COUNT( "RT.Deform.batches", listBatch.size() );
        SW_PROFILE_COUNT( "RT.Deform.uniqueMeshes", _uniqueScratchSeenMesh.size() );

        // 아래 세 구간이 preparePool 안의 무거운 단계다 — 목록이 바뀐 프레임의 풀 재구성(GPU 업로드 포함), 매 프레임의 팔레트 업로드, VAT 테이블 풀.
        {
            SW_PROFILE_SCOPE( "RT.Deform.rebuildMorphPool" );
            _meshMorphPool.update( phase, _listScratchMorphMesh, _listScratchSkinMesh, _listScratchSkinSlot,
                                   _listScratchSkinLOD, _listScratchSkinOptional,
                                   engine::EngineScopeUtil::getSubsystem<EngineConfig>()._render._meshDeformPoolMaxVertices );
            // 변형 프로그램(에디터 모디파이어 미리보기)은 레스트와 따로 바뀐다 - 번호가 바뀐 프레임에만 올린다
            _meshMorphPool.updateDeformPrograms( phase );
            _meshMorphPool.uploadDynamicVertices( phase.getDevice(), gpuScene.getDynamicMeshes() );
        }
        {
            SW_PROFILE_SCOPE( "RT.Deform.uploadSkinPalettes" );
            _meshMorphPool.uploadSkinPalettes( phase, gpuScene.getSkinPalettes(), gpuScene.findSkinPaletteRows(), gpuScene.findMorphWeights() );
            // 스킨 결과의 쓰는 벌을 바꾼다 — 다른 벌에 지난 프레임 결과가 남아 화면 속도의 지난 위치가 된다(디스패치가 이번 벌에 쓴다).
            _meshMorphPool.advanceSkinHistory();
        }

        // 배치에 구간을 기록해 둔다. upload() 가 배치 테이블(g_SwBatches)에 싣는다. 풀에 들어가지 못한 메시(상한 초과 · 버퍼 실패)는
        // kInvalidPoolBase 와 _bDeformRefused 를 받아 그리지 않는다 — 레스트 포즈로 대신 그리지 않는다(풀이 오류를 남겼다).
        gpuScene.assignMorphBases( _meshMorphPool );
        {
            SW_PROFILE_SCOPE( "RT.Deform.rebuildVertexAnimationPool" );
            _vertexAnimationPool.rebuild( phase, _listScratchVertexAnimationMesh );
        }
        gpuScene.assignVertexAnimationBases( _vertexAnimationPool );
        if ( morphDiag == MeshMorphDiagMode::SkipDispatch )
            uploadRestAsMorphResult( phase );
        SW_PROFILE_COUNT( "RT.Skin.instances", _meshMorphPool.getSkinInstanceCount() );
        SW_PROFILE_COUNT( "RT.Skin.vertices", _meshMorphPool.getSkinVertexCount() );
        SW_PROFILE_COUNT( "RT.Skin.sourceVertices", _meshMorphPool.getSkinSourceVertexCount() );
    }

    void FrameMeshDeformState::uploadRestAsMorphResult( const RHIUploadPhase& phase )
    {
        // 레스트를 결과 배치로 묶어 결과 버퍼에 올린다 — 정점 셰이더의 결과 읽기(원소 번호 · 풀기)를 컴퓨트 없이 본다. 패스 안에서 올리면 그래프가 낸 전이와 어긋나 준비 단계에서 올린다.
        // 메시마다 풀 구간(getBaseOf)에 쓴다 — 구간은 목록 순서로 이어져 있지 않다(부분 갱신).
        if ( _meshMorphPool.isDispatchable() == false )
            return;
        for ( const Mesh* pMesh : _listScratchMorphMesh )
        {
            const uint32 base = ( pMesh != nullptr ) ? _meshMorphPool.getBaseOf( pMesh ) : kInvalidPoolBase;
            if ( base == kInvalidPoolBase )
                continue;
            _listScratchRestResult.clear();
            for ( const MeshVertex& vertex : pMesh->getCPUView().getVertices() )
            {
                _listScratchRestResult.push_back( GPUDeformResult::fromVertex( vertex ) );
            }
            // 디스패치를 거르는 프레임마다 다시 쓴다. 못 쓴 프레임은 지난 결과로 그린다.
            (void)_meshMorphPool.getMorphBuffer().upload( phase, _listScratchRestResult.data(), static_cast<uint32>( _listScratchRestResult.size() * sizeof( GPUDeformResult ) ),
                                                          base * static_cast<uint32>( sizeof( GPUDeformResult ) ) );
        }
        _bDeformDispatchSkipped = SW_TRUE;
    }

    void FrameMeshDeformState::collectSkinInstances( const GPUScene& gpuScene )
    {
        _listScratchDrawnSkinSlot.clear();
        // 팔레트가 없으면 그릴 스킨 결과도 없다 — 인스턴스 전체(수십만)를 훑지 않는다.
        if ( gpuScene.getSkinPalettes().empty() )
        {
            SW_PROFILE_COUNT( "RT.Deform.skinSlots", 0 );
            return;
        }
        for ( const GPUInstance& instance : gpuScene.getInstances() )
        {
            const uint32 skinSlot = instance._skinSlot;
            if ( skinSlot == constant::InvalidIndex::kUint32 )
                continue;
            if ( skinSlot >= _listScratchDrawnSkinSlot.size() )
                _listScratchDrawnSkinSlot.resize( static_cast<size_t>( skinSlot ) + 1u, SW_FALSE );
            _listScratchDrawnSkinSlot[skinSlot] = SW_TRUE;
        }
        for ( const GPUSkinPalette& palette : gpuScene.getSkinPalettes() )
        {
            const uint32 skinSlot = palette._skinSlot._slot;
            const bool   bDrawn   = skinSlot < _listScratchDrawnSkinSlot.size() && _listScratchDrawnSkinSlot[skinSlot] == SW_TRUE;
            const bool   bSkin    = palette._mesh != nullptr && palette._mesh->hasSkin() && palette._mesh->findVertexAnimation() == nullptr;
            if ( bDrawn == false || bSkin == false )
                continue;
            _listScratchSkinMesh.push_back( palette._mesh.get() );
            _listScratchSkinSlot.push_back( palette._skinSlot );
            _listScratchSkinLOD.push_back( palette._lodIndex );
            _listScratchSkinOptional.push_back( palette._bOptional );
        }
        SW_PROFILE_COUNT( "RT.Deform.skinSlots", _listScratchSkinSlot.size() );
    }
} // namespace sw
