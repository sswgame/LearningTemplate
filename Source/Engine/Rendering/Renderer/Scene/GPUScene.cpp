#include "pch.h"

#include "Engine/Rendering/Renderer/Scene/GPUScene.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Log/LogOnce.h"
#include "Core/Math/Frustum.h"
#include "Core/Math/MathUtil.h"

#include "Engine/Base/Subsystem/EngineSubsystems.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"
#include "Engine/Rendering/Graphics/Material/Material.h"
#include "Engine/Rendering/Graphics/Material/MaterialInstance.h"
#include "Engine/Rendering/Graphics/Material/MaterialPermutation.h"
#include "Engine/Rendering/Graphics/Mesh/Mesh.h"
#include "Engine/Rendering/Graphics/Mesh/MeshRenderData.h"
#include "Engine/Rendering/Graphics/Mesh/MeshVertexAnimation.h"
#include "Engine/Rendering/Graphics/Mesh/MeshletSet.h"
#include "Engine/Rendering/Graphics/RHI/IRHIDevice.h"
#include "Engine/Rendering/Graphics/RHI/IShaderResourceSink.h"
#include "Engine/Rendering/Graphics/RHI/Transfer/RHIUploadPhase.h"
#include "Engine/Rendering/Graphics/Shader/Binding/ShaderBindingSlots.h"
#include "Engine/Rendering/Renderer/Pipeline/RenderPassTypeInfo.h"
#include "Engine/Rendering/Renderer/Scene/GPUDeformPool.h"
#include "Engine/Rendering/Renderer/Scene/GPUVertexAnimationPool.h"

namespace sw
{
    namespace
    {
        struct GPUSceneInternal
        {
            static constexpr uint32 kMinSlotCapacity = 256u;

            /** @brief 풀 밖 메시 @p mesh 의 자기 정점 · 인덱스 버퍼(렌더 프록시)를 배치 값 @p inoutBinding 에 겁니다. 프록시가 만들어져 있어야 한다. */
            static void bindMeshBuffers( GPUMeshBatchBinding& inoutBinding, const Mesh& mesh )
            {
                const MeshRenderData& renderData = mesh.getRenderData();
                inoutBinding._vertexBuffer       = renderData.getVertexBuffer();
                inoutBinding._attributeOffset    = mesh.getAttributeStreamOffset();
                inoutBinding._indexBuffer        = renderData.getIndexBuffer();
                inoutBinding._indexStride        = renderData.getIndexStride();
            }

            /**
             * @brief 배치마다 머리 원소의 프록시에 사본을 올리고(바뀐 것만), 그 상수 버퍼 인덱스와 텍스처 슬롯을 배치에 덧씁니다.
             * @details 머티리얼의 GPU 자원은 렌더 스레드만 만든다 — 게임 스레드는 불변 사본만 실어 보낸다(`MaterialRenderProxy`). 원소 업로드(g_SwMaterials)는
             *          사본의 바이트를 직접 읽으므로 원소마다 상수 버퍼를 만들지 않는다. 상수 버퍼는 원소 배열이 없는 셰이더(MaterialCB, stride 0)의 배치만, 머리 원소의 것을 쓴다 —
             *          원소 셰이더는 그 슬롯을 선언하지 않는다. 예전에는 원소 셰이더의 배치도 읽히지 않는 상수 버퍼를 만들고 값이 바뀔 때마다 같은 바이트를 두 번 올렸다.
             */
            static void bindBatchMaterialResources( IRHIDevice* pDevice, const vector<GPUMeshBatch>& listBatch, vector<GPUMeshBatchBinding>& inoutListBinding,
                                                    const vector<GPUMaterialGroup>& listGroup )
            {
                SW_ASSERT( listBatch.size() == inoutListBinding.size() );
                const bool bNativeBindless = pDevice->supportsNativeBindlessSampling();
                // 네이티브 bindless 는 텍스처 번호를 배치 칸에 담지 않아 그리기 때 바인더가 알리지 못한다 — 여기서 알린다.
                IShaderResourceSink* const pSink = bNativeBindless ? IShaderResourceSink::getTarget().get() : nullptr;
                for ( size_t batchIndex = 0; batchIndex < listBatch.size(); ++batchIndex )
                {
                    const GPUMeshBatch& batch       = listBatch[batchIndex];
                    const bool          bHasElement = batch._materialGroup < listGroup.size() && batch._materialIndex < listGroup[batch._materialGroup]._listEntry.size();
                    if ( bHasElement == false )
                        continue;
                    const MaterialRenderBinding& binding = listGroup[batch._materialGroup]._listEntry[batch._materialIndex]._binding;
                    if ( binding.isValid() == false )
                        continue;
                    GPUMeshBatchBinding& gpu = inoutListBinding[batchIndex];
                    if ( binding._data->_elementStride == 0 )
                        gpu._materialCb = binding._proxy->sync( pDevice, binding._data );
                    // 에뮬 백엔드(DX11 · GL · WebGPU)만 배치마다 텍스처 칸을 건다. 인스턴스가 덮어쓴 텍스처는 사본이 이미 얹었다.
                    gpu._emulatedMaterialTextures = GPUMeshBatchBinding::EmulatedMaterialTextureSlots::make( binding._data->_arrTextureSRV, bNativeBindless );
                    if ( pSink == nullptr )
                        continue;
                    static const hashed_string s_siteName{ "GPUScene.bindMaterials" };
                    static const hashed_string s_fieldName{ "MaterialTexture" };
                    for ( uint32 slot = 0; slot < shaderslot::kMaterialTextureCount; ++slot )
                    {
                        pSink->onShaderTextureIndex( *pDevice, binding._data->_arrTextureSRV[slot], s_siteName, s_fieldName, slot );
                    }
                }
            }
        };
    } // namespace

    void GPUScene::clear()
    {
        // 스냅샷이 든 소유(메시 · 머티리얼 · 인스턴스)를 여기서 놓는다. 디바이스보다 먼저 불러야 한다.
        _snapshot = GPUSceneSnapshot{};
        resetBatchBindings();
        _listMultiPassSortBatch.clear();
        _indirectCommandCount = 0;
        _bBatchTablesDirty    = SW_TRUE;
        // 씬을 비우면 움직임 기록도 버린다 — 다음 씬의 첫 프레임은 카메라 움직임뿐이다.
        _motionHistory.reset();
        _slotBuffer.reset();
        _pUploadedInstanceOrder.reset();
        _bInstanceOrderUploadPending = SW_TRUE;
        _bDistortionBatches          = SW_FALSE;
        _bRefractionBatches          = SW_FALSE;
        _bOrderIndependentBatches    = SW_FALSE;
        _bOutlineBatches             = SW_FALSE;
        _listScreenEffectBatch.clear();
        _meshletCulling.clear();
        _bMeshletPending = SW_FALSE;
    }

    void GPUScene::setMeshletCulling( bool bEnabled )
    {
        const uint8 enabledFlag = bEnabled ? SW_TRUE : SW_FALSE;
        if ( _bMeshletCulling == enabledFlag )
            return;
        _bMeshletCulling   = enabledFlag;
        _bBatchTablesDirty = SW_TRUE; // 압축 구간과 meshlet 일이 바뀐다
    }

    void GPUScene::setVertexPoolEnabled( bool bEnabled )
    {
        const uint8 enabledFlag = bEnabled ? SW_TRUE : SW_FALSE;
        if ( _bVertexPoolEnabled == enabledFlag )
            return;
        _bVertexPoolEnabled = enabledFlag;
        _bBatchTablesDirty  = SW_TRUE; // baseVertex · startIndex 가 바뀐다. 표와 간접 인자를 다시 올린다
    }

    void GPUScene::assignMorphBases( const GPUDeformPool& pool )
    {
        const vector<GPUMeshBatch>& listBatch = _snapshot.getAllBatches();
        for ( size_t batchIndex = 0; batchIndex < listBatch.size(); ++batchIndex )
        {
            const GPUMeshBatch&  batch = listBatch[batchIndex];
            GPUMeshBatchBinding& gpu   = _listBatchBinding[batchIndex];
            // 구간 · LOD 배치도 메시 시작 그대로다 — 인덱스가 메시 안 번호라 셰이더의 로컬 번호가 곧 메시 안 번호다(binding.hlsli MorphPool::computeElement).
            const uint32 meshBase = pool.getBaseOf( batch._mesh.get() );
            if ( gpu._morphVertexBase != meshBase )
                _bBatchTablesDirty = SW_TRUE; // 표가 이 값을 든다. 바뀌면 다시 올린다
            gpu._morphVertexBase = meshBase;
            // 모프가 필요한데 풀에 없다(상한 초과 · 버퍼 실패, 풀이 오류를 남겼다) — 레스트 포즈로 대신 그리지 않고 이 배치를 거른다.
            // 스킨 메시는 결과가 칸마다라 인스턴스 단위로 거른다(칸 표에 없는 칸의 정점 셰이더가 NaN 위치로 버린다, binding.hlsli MorphPool::loadVertex).
            // VAT 메시는 모프 풀이 아니라 VAT 풀이 판정한다(assignVertexAnimationBases).
            const Mesh* pMesh        = batch._mesh.get();
            const bool  bNeedsDeform = pMesh != nullptr && pMesh->findVertexAnimation() == nullptr && pMesh->hasSkin() == false && pMesh->isGPUMorphEnabled();
            gpu._bDeformRefused      = ( bNeedsDeform && meshBase == kInvalidPoolBase ) ? SW_TRUE : SW_FALSE;
        }
    }

    void GPUScene::assignVertexAnimationBases( const GPUVertexAnimationPool& pool )
    {
        const vector<GPUMeshBatch>& listBatch = _snapshot.getAllBatches();
        for ( size_t batchIndex = 0; batchIndex < listBatch.size(); ++batchIndex )
        {
            const GPUMeshBatch&  batch = listBatch[batchIndex];
            GPUMeshBatchBinding& gpu   = _listBatchBinding[batchIndex];
            const uint32         base  = pool.getBaseOf( batch._mesh.get() );
            if ( gpu._vertexAnimationBase != base )
                _bBatchTablesDirty = SW_TRUE; // 표가 이 값을 든다. 바뀌면 다시 올린다
            gpu._vertexAnimationBase = base;
            // VAT 가 있는데 풀에 없다(상한 초과 · 버퍼 실패, 풀이 오류를 남겼다) — 바인드 포즈로 대신 그리지 않고 이 배치를 거른다.
            const Mesh*                pMesh       = batch._mesh.get();
            const MeshVertexAnimation* pAnimation  = ( pMesh != nullptr ) ? pMesh->findVertexAnimation() : nullptr;
            const bool                 bNeedsTable = pAnimation != nullptr && pAnimation->isEmpty() == false;
            if ( bNeedsTable && base == kInvalidPoolBase )
                gpu._bDeformRefused = SW_TRUE;
        }
    }

    bool GPUScene::upload( const RHIUploadPhase& phase, uint32 meshPoolMaxVertices )
    {
        IRHIDevice* const pDevice = &phase.getDevice();
        SW_PROFILE_SCOPE( "RT.GPUScene.upload" );
        pDevice->assumeRenderThreadRole(); // 렌더 쪽 객체다 — 다른 스레드의 그리기는 렌더 명령으로 넘긴다(`RenderThread::executeAndWait`)

        const bool bNothingToUploadScene = _snapshot.getInstances().empty() || _snapshot.getAllBatches().empty();
        if ( bNothingToUploadScene )
            return false;

        // RT 에서만 하는 두 가지: 머티리얼 사본을 프록시의 상수 버퍼에 올리고, 메시를 GPU 에 올린다(정점 풀, 풀 밖이면 initRHI).
        {
            SW_PROFILE_SCOPE( "RT.GPUScene.bindMaterials" );
            GPUSceneInternal::bindBatchMaterialResources( pDevice, _snapshot.getAllBatches(), _listBatchBinding, _snapshot.getMaterialGroups() );
        }
        updateVertexPool( pDevice, meshPoolMaxVertices );
        applyMeshletJobs();
        if ( _bMeshletPending != SW_FALSE )
            _bBatchTablesDirty = SW_TRUE;
        // 머티리얼 데이터 구조버퍼(셰이더 타입별). 값이 프레임마다 바뀔 수 있어 스냅샷 dirty 와 무관하게 매번 본다(바이트가 같으면 올리지 않는다).
        {
            SW_PROFILE_SCOPE( "RT.GPUScene.uploadMaterials" );
            _materialGroupBuffers.upload( phase, _snapshot.shareMaterialGroups() );
            _materialGroupBuffers.bind( _snapshot.getMaterialGroups(), _snapshot.getAllBatches(), _listBatchBinding );
        }
        // 불투명 · 투명 배치는 같은 목록의 구간 뷰라(GPUSceneSnapshot) 렌더 쪽 값(`_listBatchBinding`)도 한 벌이다.
        uploadMotionHistory( phase );

        // CPU 스냅샷이 그대로면 인스턴스 버퍼 · 간접 인자 재업로드를 생략한다.
        // 컬링 컴퓨트가 개수를 InterlockedAdd 로 만드는 동안 개수는 매 프레임 0 으로 되돌아가야 하는데, 그 일은 GPU 가 컬링 바로 앞에서 한다
        // (IndirectArgsReset — FrameGPUCulling::dispatchCullGroup). 그 커널이 없으면 GPU 가 개수를 맡지 않는다(usesGPUGeneratedCommands).
        // 배치 표 · 간접 인자는 스냅샷이 그대로여도 풀 오프셋이 바뀌면(_bBatchTablesDirty) 다시 올린다.
        // 앞 호출의 인스턴스 · 차례 업로드가 `Busy` 였으면 스냅샷이 그대로여도 다시 낸다.
        const bool bCPUDirty    = _snapshot._bCPUDirty != SW_FALSE || _bInstanceUploadRetry != SW_FALSE || _instances._buffer == nullptr || _cullArgs._buffer == nullptr;
        const bool bTablesClean = _bBatchTablesDirty == SW_FALSE && _cpuFiltered.isDirty() == false;
        if ( bCPUDirty == false && bTablesClean )
            return true;

        const uint32 argsCount = static_cast<uint32>( _snapshot.getAllBatches().size() );
        if ( bCPUDirty )
            uploadInstanceAndVisibleBuffers( phase );

        SW_PROFILE_SCOPE( "RT.GPUScene.batchTables" );
        // meshlet 일은 압축 구간보다 먼저 정한다 — 맡은 배치는 구간에서 뺀다(`collectCompactSegments`).
        RHISubmitResult tablesResult = rebuildMeshletJobs( phase );
        tablesResult                 = RHIBusyRetry::mergeSubmitResults( tablesResult, uploadBatchTable( phase, argsCount ) );
        // 컴퓨트가 개수를 만들려면 가시 목록과 배치 구간이 둘 다 있어야 한다. 하나라도 없으면 개수를
        // 0 으로 올리면 안 된다. 컬링이 못 도는데 개수가 0 이면 그 프레임은 아무것도 안 그려진다.
        // 그래서 "요청했다"(_bGPUIndirectCountsRequested)와 "실제로 된다"(_bGPUFillsIndirectCounts)를 나눠 둔다.
        _bGPUFillsIndirectCounts =
            ( _bGPUIndirectCountsRequested != SW_FALSE && _batchInfo._buffer != nullptr && argsCount > 0 && hasAllVisibleBuffers() ) ? 1u : 0u;
        if ( _bGPUFillsIndirectCounts == SW_FALSE )
        {
            _meshletCulling.clear();
            applyMeshletJobs();
        }
        populateIndirectCommands( argsCount );
        if ( _bGPUFillsIndirectCounts != SW_FALSE )
            _cpuFiltered.clear();
        else
            _cpuFiltered.refresh( phase, _snapshot, _listSlotVisibility );
        tablesResult = RHIBusyRetry::mergeSubmitResults( tablesResult, uploadIndirectArgs( phase, argsCount ) );
        // meshlet 구간까지 담는 인자 버퍼를 못 만들었으면 그 배치들은 배치 단위 인자로 그린다.
        if ( _cullArgs._capacityElements < getMeshletArgsBase( GPUMeshletCulling::kViewCount ) )
        {
            _meshletCulling.clear();
            applyMeshletJobs();
        }

        // 인자 버퍼를 하나라도 못 만들었으면 컴퓨트가 개수를 만들 수 없다. 개수 0 짜리 인자로 그리면
        // 그 뷰는 빈 화면이 된다. 플래그를 내리고 CPU 개수로 다시 올린다(컬링이 없는 길 — 능력이 아니라 버퍼가 없을 때).
        if ( _bGPUFillsIndirectCounts != SW_FALSE && hasAllCullViewBuffers() == false )
        {
            _bGPUFillsIndirectCounts = SW_FALSE;
            _meshletCulling.clear();
            applyMeshletJobs();
            _cpuFiltered.refresh( phase, _snapshot, _listSlotVisibility );
            tablesResult = RHIBusyRetry::mergeSubmitResults( tablesResult, uploadCPUIndirectCounts( pDevice ) );
        }
        // 컬링이 도는 프레임은 슬롯마다의 가시 구간을 시작 인스턴스로 건너뛰므로 스트림이 마지막 슬롯의 그리는 칸 끝까지다(`fillSlotArgs` — 성긴 칸 · 블록 칸은 그리지 않는다).
        // 컬링이 없으면 거는 목록의 길이다.
        const uint32 drawnVisibleEnd = _cullLayout._slotCount > 0 ? _cullLayout.getVisibleBase( _cullLayout._slotCount - 1u ) + _snapshot.getVisibleSlotCount() : 0u;
        ensureInstanceSlotStream( pDevice, _bGPUFillsIndirectCounts != SW_FALSE ? drawnVisibleEnd : MathUtil::max( _snapshot.getVisibleSlotCount(), getCPUFilteredInstanceListCount() ) );

        _indirectCommandCount = argsCount;
        _snapshot._bCPUDirty  = SW_FALSE;
        // 표 · 간접 인자를 못 올렸으면 더티로 남겨 다음 호출이 다시 낸다. 표는 프레임마다 다시 짓는 작은 값이라 `Rejected`(버퍼 생성 실패 포함)도 다시 낸다.
        _bBatchTablesDirty = tablesResult != RHISubmitResult::Accepted ? SW_TRUE : SW_FALSE;

        return _instances._buffer != nullptr && _cullArgs._buffer != nullptr;
    }

    void GPUScene::updateVertexPool( IRHIDevice* pDevice, uint32 meshPoolMaxVertices )
    {
        // 정점 풀: 배치 메시 모두를 한 정점 버퍼 · 한 인덱스 버퍼에 모은다. 집합이 같으면 아무것도 하지 않고, 바뀌면 들어오고 나간 메시의 구간만 고친다(CPU 사본에서 올린다).
        // 풀에 든 배치는 풀 버퍼와 시작으로 그리고(같은 버퍼 → 멀티 드로우로 묶인다), 못 든 배치만 자기 정점 · 인덱스 버퍼(시작 0)를 만들어 그린다.
        // 동적 메시(예: 천)도 풀에 든다. 구간은 그대로 두고 스냅샷의 이번 벌만 덮어 올린다(`uploadDynamicVertices`) — 메시 · 버퍼 생성과 배치 재구성이 없다
        // (게임 스레드도 동적 메시를 업로드 큐에 넣지 않는다).
        // 이 구간의 시간이 부분 갱신의 전/후 측정값이다.
        {
            SW_PROFILE_SCOPE( "RT.GPUScene.vertexPool" );
            _listScratchPoolMesh.clear();
            if ( _bVertexPoolEnabled != SW_FALSE )
            {
                _listScratchPoolMesh.reserve( _snapshot.getAllBatches().size() );
                for ( const GPUMeshBatch& batch : _snapshot.getAllBatches() )
                {
                    _listScratchPoolMesh.push_back( batch._mesh.get() );
                }
            }
            // 풀 메시도 렌더 프록시 정점 버퍼를 가진다 — 풀이 CPU 정점 대신 그 버퍼에서 GPU 복사로 채운다. 동적 메시는 프록시 없이
            // 스냅샷의 벌을 스테이징으로 올린다. 업로드 큐가 넘기기 전에 만드는 메시는 여기서 만들지 않는다(만드는 쪽은 하나다).
            const bool bCreatedBeforeHandoff = _snapshot._bMeshesCreatedBeforeHandoff == SW_TRUE;
            for ( Mesh* pMesh : _listScratchPoolMesh )
            {
                const bool bNeedsProxy = pMesh != nullptr && pMesh->isDynamic() == false && bCreatedBeforeHandoff == false && pMesh->getRenderData().isRHIValid() == false;
                if ( bNeedsProxy )
                    (void)pMesh->getRenderData().initRHI( pDevice ); // 실패하면 풀이 CPU 정점으로 채운다(그쪽이 오류를 남긴다)
            }
            // 끈 상태면 빈 목록으로 빌드해 풀이 비워진다. 배치는 아래에서 자기 정점 · 인덱스 버퍼(시작 0)로 돌아간다.
            for ( GPUMeshVertexPool& pool : _arrVertexPool ) // 각 풀이 자기 형식의 메시만 담는다
            {
                if ( pool.update( pDevice, _listScratchPoolMesh, meshPoolMaxVertices ) )
                    _bBatchTablesDirty = SW_TRUE;
                // 정점이 바뀌면 배치 표의 경계도 바뀐다.
                if ( pool.uploadDynamicVertices( *pDevice, _snapshot.getDynamicMeshes() ) )
                    _bBatchTablesDirty = SW_TRUE;
            }
        }
        SW_PROFILE_SCOPE( "RT.GPUScene.uploadMeshes" );
        const vector<GPUMeshBatch>& listBatch = _snapshot.getAllBatches();
        for ( size_t batchIndex = 0; batchIndex < listBatch.size(); ++batchIndex )
        {
            const GPUMeshBatch&                batch     = listBatch[batchIndex];
            GPUMeshBatchBinding&               gpu       = _listBatchBinding[batchIndex];
            const MeshVertexFormat             format    = batch._mesh != nullptr ? batch._mesh->getVertexFormat() : MeshVertexFormat::Packed;
            const GPUMeshVertexPool&           pool      = _arrVertexPool[static_cast<size_t>( format )];
            const GPUMeshVertexPool::Placement placement = pool.getPlacementOf( batch._mesh.get() );
            if ( placement._baseVertex != kInvalidPoolBase && pool.getVertexBuffer() != nullptr )
            {
                gpu._vertexBuffer    = pool.getVertexBuffer();
                gpu._attributeOffset = pool.getAttributeOffset();
                gpu._indexBuffer     = pool.getIndexBuffer();
                gpu._indexStride     = sizeof( uint32 );
                gpu._baseVertex      = placement._baseVertex;
                gpu._firstIndex      = placement._firstIndex + batch._sectionFirstIndex;
                continue;
            }
            // 풀 밖(풀을 껐거나 못 든 메시) — 자기 정점 · 인덱스 버퍼로 그린다. 구간의 첫 인덱스부터.
            gpu._vertexBuffer = nullptr;
            gpu._indexBuffer  = nullptr;
            gpu._baseVertex   = 0;
            gpu._firstIndex   = batch._sectionFirstIndex;
            if ( batch._mesh == nullptr )
                continue;
            // 만드는 쪽은 하나다 — 게임 스레드가 넘기기 전에 만든 스냅샷이면(동적 메시 밖) 여기서 다시 만들지 않는다. 없으면 그 쪽이 실패했다(그쪽이 이미 알렸다).
            const GPUDynamicMesh* pDynamic              = _snapshot.findDynamicMesh( batch._mesh.get() );
            const bool            bCreatedBeforeHandoff = _snapshot._bMeshesCreatedBeforeHandoff == SW_TRUE && pDynamic == nullptr;
            bool                  bReady                = false;
            if ( pDynamic != nullptr )
            {
                const MeshRenderData::DynamicUpload uploadResult = batch._mesh->getRenderData().updateDynamicRHI( pDevice, pDynamic->_pVertices );
                bReady                                           = uploadResult != MeshRenderData::DynamicUpload::NoBuffer;
                if ( uploadResult == MeshRenderData::DynamicUpload::Uploaded )
                    _bBatchTablesDirty = SW_TRUE; // 풀 밖에는 벌이 바뀌었는지 알리는 다른 신호가 없다 — 배치 표의 경계를 다시 올린다
            }
            else
            {
                bReady = bCreatedBeforeHandoff ? batch._mesh->getRenderData().isRHIValid() : batch._mesh->getRenderData().initRHI( pDevice );
            }
            if ( bReady )
                GPUSceneInternal::bindMeshBuffers( gpu, *batch._mesh );
            else if ( bCreatedBeforeHandoff )
                SW_LOG_ERROR_ONCE_ID( "GPUScene.MeshNotCreatedBeforeHandoff", "A mesh in the snapshot has no vertex buffer although the upload queue owns its creation - it is not drawn" );
        }
    }

    void GPUScene::recordFrameUploads( IRHICommandList& cmd, IRHIDevice& device )
    {
        for ( GPUMeshVertexPool& pool : _arrVertexPool )
        {
            pool.recordPendingCopies( cmd, device );
        }
    }

    void GPUScene::syncSlotInstances()
    {
        SW_PROFILE_SCOPE( "RT.GPUScene.slotInstances" );
        // 지난 움직임 계산이 칸 순 사본을 읽는다 — 결과를 읽은 쪽이 없던 프레임(빈 씬의 `upload` 는 일찍 돌아온다)에는 아직 돌고 있을 수 있다.
        _motionHistory.wait();
        // 스냅샷이 칸 순이다 — 바뀐 칸 구간만 견주어 받는다(배치를 다시 나눈 빌드는 "전체" 라 모든 칸을 견주되 내용이 같은 칸은 올리지 않는다).
        _slotBuffer.apply( _snapshot.getInstances(), _snapshot._listDirtyInstanceRange, _snapshot._bAllInstancesDirty != SW_FALSE );
        // 차례 목록은 공유 목록이라 포인터가 같으면 그대로다.
        if ( _pUploadedInstanceOrder != _snapshot._pListInstanceSlot )
            _bInstanceOrderUploadPending = SW_TRUE;
    }

    void GPUScene::uploadInstanceAndVisibleBuffers( const RHIUploadPhase& phase )
    {
        IRHIDevice* const pDevice = &phase.getDevice();
        // UnorderedAccess 를 함께 요구한다. instance_animation 컴퓨트가 월드 행렬을 고쳐 쓴다. 못 만드는
        // 백엔드 · 드라이버면 슬롯이 SRV 전용으로 한 번 더 시도해 그리기는 그대로 살린다.
        constexpr uint32           kStride    = static_cast<uint32>( sizeof( GPUInstance ) );
        const vector<GPUInstance>& listSlot   = _slotBuffer.getSlots();
        const uint32               slotCount  = static_cast<uint32>( listSlot.size() );
        const uint32               orderCount = _snapshot.getInstanceOrderCount();
        RHISubmitResult            slotResult = RHISubmitResult::Accepted;
        {
            SW_PROFILE_SCOPE( "RT.GPUScene.instanceBuffer" );
            // 칸 순 버퍼다 — 원소 번호가 GPUScene 칸이다. 새로 만든 버퍼에는 아직 아무것도 없으므로 전체를 올린다(핸들이 바뀌었으면 다시 만들어진 것이다).
            const uint64 generationBefore = _instances._generation; // 다시 만들었는지는 핸들이 아니라 세대 번호로 본다 — 다시 만든 버퍼가 같은 핸들 번호를 받을 수 있다
            if ( _instances.ensureCapacity( pDevice, kStride, slotCount, kRHIStructuredReadWriteUsage, true, true, nullptr ) )
                slotResult = uploadDirtySlots( phase, _slotBuffer.getDirtySlots(), _instances, listSlot.data(), kStride, slotCount, generationBefore );
        }
        const RHISubmitResult orderResult = uploadInstanceOrder( phase );
        const bool            bBusy       = slotResult == RHISubmitResult::Busy || orderResult == RHISubmitResult::Busy;
        _bInstanceUploadRetry             = bBusy ? SW_TRUE : SW_FALSE;

        // 가시 인스턴스 ID 버퍼. 컬링 컴퓨트가 살아남은 인스턴스의 원본 인덱스를 배치 구간에 압축해
        // 넣고(언리얼 FInstanceCullingContext 의 InstanceIDBuffer), 정점 셰이더가 그 순서로 읽는다.
        // 목록은 절두체에 종속이라 슬롯마다 자기 구간이 있다(`GPUCullLayout`).
        // 가시 목록은 인스턴스 수가 아니라 가시 구간의 합만큼이다(LOD 그룹의 낮은 단계 배치가 구간을 더 가진다). 슬롯마다 그 두 배와 블록 칸을 더 잡아 컬링이 차례를 지키며 압축한다.
        SW_PROFILE_SCOPE( "RT.GPUScene.visibleBuffers" );
        _cullLayout._visiblePerSlot = GPUCullLayout::computeVisiblePerSlot( _snapshot.getVisibleSlotCount(), static_cast<uint32>( _snapshot.getAllBatches().size() ) );
        // 인스턴스가 0 이면 버퍼를 놓는 것이라 false 가 맞다.
        const uint32 visibleCount   = _cullLayout.getVisibleCount();
        const bool   bVisibleBuffer = _cullVisible.ensureCapacity( pDevice, static_cast<uint32>( sizeof( uint32 ) ), visibleCount, kRHIStructuredReadWriteUsage, true, true, nullptr );
        if ( bVisibleBuffer == false && visibleCount > 0 )
            SW_LOG_ERROR_ONCE_ID( "GPUScene.FailedCreateVisibleInstance", "Failed to create the visible instance buffer (%# slots over %# cull slots)", visibleCount, _cullLayout._slotCount );
        // 가시 목록 항목은 아래 24비트가 인스턴스 번호(칸)다(다음 3비트는 LOD 단계, 위쪽 5비트는 크로스페이드 코드 — instance_data.hlsli `kVisibleEntryIDMask`).
        // 투명 정렬 배치는 컬링이 차례를 적었다가 정렬이 칸으로 바꾼다 — 차례도 같은 칸에 든다.
        SW_ASSERT( MathUtil::max( slotCount, orderCount ) <= SW_VISIBLE_ENTRY_ID_MASK );
        ensureLODStateBuffers( pDevice, slotCount );
    }

    RHISubmitResult GPUScene::uploadInstanceOrder( const RHIUploadPhase& phase )
    {
        IRHIDevice* const pDevice = &phase.getDevice();
        SW_PROFILE_SCOPE( "RT.GPUScene.instanceOrder" );
        const vector<uint32>* pListOrder = _snapshot._pListInstanceSlot.get();
        const uint32          orderCount = _snapshot.getInstanceOrderCount();
        if ( pListOrder == nullptr )
        {
            // 차례가 곧 칸인 스냅샷 — 항등 목록을 건다(한 셰이더가 늘 목록을 거쳐 읽는다).
            if ( _listScratchIdentityOrder.size() != orderCount )
            {
                _listScratchIdentityOrder.resize( orderCount );
                for ( uint32 orderIndex = 0; orderIndex < orderCount; ++orderIndex )
                {
                    _listScratchIdentityOrder[orderIndex] = orderIndex;
                }
                _bInstanceOrderUploadPending = SW_TRUE;
            }
            pListOrder = &_listScratchIdentityOrder;
        }
        SW_ASSERT( pListOrder->size() == orderCount );              // 빌더가 차례(인스턴스)마다 칸 하나를 싣는다
        const uint64 generationBefore = _instanceOrder._generation; // 다시 만들었는지는 핸들이 아니라 세대 번호로 본다 — 다시 만든 버퍼가 같은 핸들 번호를 받을 수 있다
        if ( _instanceOrder.ensureCapacity( pDevice, static_cast<uint32>( sizeof( uint32 ) ), orderCount, kRHIStructuredReadUsage, true, false, nullptr ) == false )
        {
            if ( orderCount > 0 )
                SW_LOG_ERROR_ONCE_ID( "GPUScene.FailedCreateInstanceOrder", "Failed to create the instance order buffer (%# entries) - scene meshes are not drawn", orderCount );
            return RHISubmitResult::Rejected;
        }
        if ( _instanceOrder._generation == generationBefore && _bInstanceOrderUploadPending == SW_FALSE )
            return RHISubmitResult::Accepted;
        // 같은 버퍼에 바뀐 구간의 기준 목록(빌더가 앞에 발행한 것)이 올라가 있으면 그 구간만 올린다 — 목록을 견주지 않는다. 아니면(받지 못한 스냅샷 · 새 버퍼 ·
        // 항등 목록 · 지난 업로드 실패) 통째로 올린다.
        const uint32    orderBytes      = orderCount * static_cast<uint32>( sizeof( uint32 ) );
        const bool      bBaseIsUploaded = _instanceOrder._generation == generationBefore && _pUploadedInstanceOrder != nullptr &&
                                          _pUploadedInstanceOrder == _snapshot._pListInstanceSlotBase;
        RHISubmitResult result          = RHISubmitResult::Accepted;
        if ( bBaseIsUploaded )
        {
            {
                SW_PROFILE_SCOPE( "RT.GPUScene.instanceOrder.regions" );
                _listScratchCopyRegion.clear();
                for ( const GPUInstanceDirtyRange& range : _snapshot._listDirtyOrderRange )
                {
                    const uint32 offset = range._start * static_cast<uint32>( sizeof( uint32 ) );
                    RHIStructuredBuffer::appendDirtyRegion( _listScratchCopyRegion, RHIBufferCopyRegion{ offset, offset, range._count * static_cast<uint32>( sizeof( uint32 ) ) } );
                }
            }
            {
                SW_PROFILE_SCOPE( "RT.GPUScene.instanceOrder.upload" );
                result = _instanceOrder.uploadDirtyRegions( phase, pListOrder->data(), orderBytes, _listScratchCopyRegion );
            }
            SW_PROFILE_COUNT( "RT.GPUScene.instanceOrder.uploadedBytes", RHIBufferCopyRegion::sumBytes( _listScratchCopyRegion ) );
        }
        else
        {
            SW_PROFILE_COUNT( "RT.GPUScene.instanceOrder.uploadedBytes", orderBytes );
            SW_PROFILE_SCOPE( "RT.GPUScene.instanceOrder.upload" );
            result = _instanceOrder.upload( phase, pListOrder->data(), orderBytes );
        }
        // 못 올렸으면 올린 목록을 잊는다. 다음에 통째로 다시 낸다(`Busy` 는 다음 `upload` 가 낸다 — `_bInstanceUploadRetry`).
        if ( result != RHISubmitResult::Accepted )
        {
            _pUploadedInstanceOrder.reset();
            _bInstanceOrderUploadPending = SW_TRUE;
            return result;
        }
        // 항등 목록(스크래치)은 공유 목록이 아니라 기억하지 않는다 — 다음에는 통째로 올린다.
        _pUploadedInstanceOrder      = _snapshot._pListInstanceSlot;
        _bInstanceOrderUploadPending = SW_FALSE;
        return result;
    }

    void GPUScene::ensureLODStateBuffers( IRHIDevice* pDevice, uint32 slotCount )
    {
        // 전환 상태는 LOD 그룹이 있을 때만 필요하다. 없으면 놓아 칸 수만큼의 메모리를 뷰마다 들고 있지 않는다.
        // 칸마다 하나다(컬링이 칸 번호로 읽는다) — 칸을 다시 쓴 것은 상태에 함께 적은 차례(`GPUInstance::_slotSerial`)로 컬링이 알아채 처음부터 한다.
        const uint32             perSlot        = _snapshot.hasLODGroups() ? slotCount : 0u;
        constexpr RHIBufferUsage kLODStateUsage = RHIBufferUsage::Structured | RHIBufferUsage::UnorderedAccess;
        const bool               bMoved         = perSlot != _cullLayout._lodStatePerSlot; // 슬롯 구간의 시작이 옮겨졌다
        _cullLayout._lodStatePerSlot            = perSlot;
        const uint32 stateCount                 = _cullLayout.getLODStateCount();
        const uint64 generationBefore           = _cullLODState._generation; // 다시 만들었는지는 핸들이 아니라 세대 번호로 본다 — 다시 만든 버퍼가 같은 핸들 번호를 받을 수 있다
        const bool   bEnsured                   = _cullLODState.ensureCapacity( pDevice, static_cast<uint32>( sizeof( uint32 ) ), stateCount, kLODStateUsage, false, true, nullptr );
        if ( bEnsured == false && stateCount > 0 )
            SW_LOG_ERROR_ONCE_ID( "GPUScene.FailedCreateLODState", "Failed to create the LOD state buffer (%# entries) - LOD levels switch without a crossfade", stateCount );
        // 새 버퍼 · 옮긴 구간의 내용은 정해져 있지 않다. 다음 컬링이 슬롯마다 비운다.
        if ( bMoved || _cullLODState._generation != generationBefore )
            _listLODStateUndefined.assign( _listLODStateUndefined.size(), SW_TRUE );
    }

    bool GPUScene::takeLODStateReset( uint32 cullViewIndex )
    {
        if ( cullViewIndex >= _listLODStateUndefined.size() || _listLODStateUndefined[cullViewIndex] == SW_FALSE )
            return false;
        _listLODStateUndefined[cullViewIndex] = SW_FALSE;
        return true;
    }

    void GPUScene::refreshScreenEffectBatches()
    {
        _bDistortionBatches       = SW_FALSE;
        _bRefractionBatches       = SW_FALSE;
        _bOrderIndependentBatches = SW_FALSE;
        _bOutlineBatches          = SW_FALSE;
        _listScreenEffectBatch.clear();
        const vector<GPUMeshBatch>& listBatch = _snapshot.getAllBatches();
        for ( uint32 batchIndex = 0; batchIndex < static_cast<uint32>( listBatch.size() ); ++batchIndex )
        {
            const GPUMeshBatch&         batch        = listBatch[batchIndex];
            const GPUShaderPermutation* pPermutation = batch._shaderPermutation == kInvalidShaderPermutation ? nullptr : findShaderPermutation( batch._shaderPermutation );
            if ( pPermutation == nullptr )
                continue;
            bool bDistortion = false;
            bool bRefraction = false;
            for ( const string& define : pPermutation->_listDefine )
            {
                bDistortion = bDistortion || define == kMaterialDistortionDefine;
                bRefraction = bRefraction || define == kMaterialRefractionDefine;
                if ( define == kMaterialOrderIndependentDefine )
                    _bOrderIndependentBatches = SW_TRUE;
                if ( define == kMaterialOutlineDefine )
                    _bOutlineBatches = SW_TRUE;
            }
            if ( bDistortion == false && bRefraction == false )
                continue;
            _bDistortionBatches = ( _bDistortionBatches != SW_FALSE || bDistortion ) ? SW_TRUE : SW_FALSE;
            _bRefractionBatches = ( _bRefractionBatches != SW_FALSE || bRefraction ) ? SW_TRUE : SW_FALSE;
            _listScreenEffectBatch.push_back( ScreenEffectBatch{ batchIndex, bRefraction ? SW_TRUE : SW_FALSE, bDistortion ? SW_TRUE : SW_FALSE } );
        }
    }

    bool GPUScene::mayDrawInFrustum( uint32 batchIndex, const Frustum& frustum ) const
    {
        // GPU 와 CPU 의 부동소수 반올림이 갈라도 CPU 가 먼저 "밖" 이라 하지 않게 반지름을 넓힌다(배율 + 1 cm).
        constexpr float32           kRadiusScale = 1.01f;
        constexpr float32           kRadiusPad   = 0.01f;
        const vector<GPUMeshBatch>& listBatch    = _snapshot.getAllBatches();
        if ( batchIndex >= listBatch.size() )
            return true;
        const GPUMeshBatch& batch = listBatch[batchIndex];
        // LOD 낮은 단계는 인스턴스를 머리 배치와 나눠 가진다. GPU 메시 입자는 GPU 가 칸의 행렬 · 경계를 쓴다(불투명 배치에만 실린다).
        if ( batch._instanceCount == 0 )
            return batch.hasDrawSlots();
        if ( batch._blendMode == BlendMode::Opaque && _snapshot._particles._listMeshEmitter.empty() == false )
            return true;
        const vector<GPUInstance>& listInstance = _snapshot.getInstances();
        const vector<uint32>*      pListOrder   = _snapshot._pListInstanceSlot.get();
        for ( uint32 orderIndex = batch._instanceBase; orderIndex < batch._instanceBase + batch._instanceCount; ++orderIndex )
        {
            const uint32 slot = pListOrder != nullptr ? ( orderIndex < pListOrder->size() ? ( *pListOrder )[orderIndex] : constant::InvalidIndex::kUint32 ) : orderIndex;
            if ( slot >= listInstance.size() )
                return true;
            const GPUInstance& instance = listInstance[slot];
            // 돌리는 인스턴스는 GPU 가 회전 뒤 경계 중심을 다시 맞춘다(instance_animation.hlsl). CPU 값은 회전 전 것이다.
            if ( instance._spinSeed != 0 || frustum.overlapsSphere( instance._boundsCenter, instance._boundsRadius * kRadiusScale + kRadiusPad ) )
                return true;
        }
        return false;
    }

    void GPUScene::advanceMotionHistory()
    {
        // 칸 순이다 — 정점 셰이더가 칸 번호로 지난 행렬을 읽는다(binding.hlsli `InstanceData::loadPreviousWorld`). 구멍은 열쇠가 0 이라 기록이 없다.
        _slotBuffer.takeChangedSlots( _listScratchChangedSlot );
        _motionHistory.update( _slotBuffer.getSlots(), _listScratchChangedSlot );
    }

    void GPUScene::uploadMotionHistory( const RHIUploadPhase& phase )
    {
        IRHIDevice* const pDevice = &phase.getDevice();
        SW_PROFILE_SCOPE( "RT.GPUScene.motionHistoryUpload" );
        constexpr uint32        kStride           = static_cast<uint32>( sizeof( float4x4 ) );
        const vector<float4x4>& listPreviousWorld = _motionHistory.getPreviousWorlds();
        const uint32            count             = static_cast<uint32>( listPreviousWorld.size() );
        const uint64            generationBefore  = _previousInstanceWorlds._generation; // 세대 번호로 본다 — 다시 만든 버퍼가 같은 핸들 번호를 받을 수 있다
        if ( _previousInstanceWorlds.ensureCapacity( pDevice, kStride, count, kRHIStructuredReadUsage, true, false, nullptr ) == false )
        {
            if ( count > 0 )
                SW_LOG_ERROR_ONCE_ID( "GPUScene.FailedCreatePrevInstanceWorld", "Failed to create the previous instance world buffer (%# instances) - objects get camera-only velocity", count );
            _previousInstanceWorldCount = 0;
            return;
        }
        // 결과를 보지 않는다 — 이 함수는 `upload` 마다 돌아, 못 올린 칸은 다음 호출이 다시 낸다.
        (void)uploadDirtySlots( phase, _motionHistory.getDirtySlots(), _previousInstanceWorlds, listPreviousWorld.data(), kStride, count, generationBefore );
        _previousInstanceWorldCount = count;
    }

    RHISubmitResult GPUScene::uploadDirtySlots( const RHIUploadPhase& phase, GPUSceneDirtySlots& dirty, RHIStructuredBuffer& buffer, const void* pData, uint32 stride, uint32 count,
                                                uint64 generationBefore )
    {
        // 새로 만든 버퍼에는 아직 아무것도 없으므로 전체를 올린다. 다시 만들었는지는 핸들이 아니라 세대 번호로 본다 — 다시 만든 버퍼가 같은 핸들 번호를 받을 수 있다.
        // 바뀐 칸만으로 전체 문턱을 넘으면 구간을 만들지(정렬하지) 않고 전체를 올린다.
        const uint64 dirtyBytes = static_cast<uint64>( dirty.getCount() ) * stride;
        if ( buffer._generation != generationBefore || RHIStructuredBuffer::shouldUploadWhole( dirtyBytes, static_cast<uint64>( count ) * stride ) )
            dirty.markFullUpload();
        RHISubmitResult result = RHISubmitResult::Accepted;
        static_assert( RHIStructuredBuffer::kDirtyMergeGapBytes >= sizeof( GPUInstance ), "한 칸 걸러 바뀐 인스턴스가 한 조각으로 붙어야 한다" );
        if ( dirty.collectRuns( _listScratchSlotRun ) )
        {
            // 바뀐 칸만 흩어 올린다 — 한 번의 호출이다(구간마다 부르면 스테이징 확보 · 제출이 되풀이된다). 업로드가 가까운 구간을 사이 칸까지 붙인다.
            // 사이 칸 가운데 GPU 가 고쳐 쓰는 인스턴스는 CPU 값으로 덮였다가 같은 프레임에 다시 써진다(instance_animation 은 절대 시간에서,
            // vfx_mesh_instance 는 입자 상태에서 매 프레임 쓴다. 전체 업로드도 같은 칸을 덮는다).
            _listScratchCopyRegion.clear();
            _listScratchCopyRegion.reserve( _listScratchSlotRun.size() );
            for ( const GPUInstanceDirtyRange& run : _listScratchSlotRun )
            {
                RHIStructuredBuffer::appendDirtyRegion( _listScratchCopyRegion, RHIBufferCopyRegion{ run._start * stride, run._start * stride, run._count * stride } );
            }
            result = buffer.uploadDirtyRegions( phase, pData, count * stride, _listScratchCopyRegion );
        }
        else
        {
            result = buffer.upload( phase, pData, count * stride );
        }
        dirty.clear();
        // 못 올린 칸은 어느 것인지 따로 들지 않는다. 다음에 통째로 다시 낸다(Busy 는 드물다).
        if ( result != RHISubmitResult::Accepted )
            dirty.markFullUpload();
        return result;
    }

    RHISubmitResult GPUScene::uploadBatchTable( const RHIUploadPhase& phase, uint32 argsCount )
    {
        IRHIDevice* const pDevice = &phase.getDevice();
        // 배치 표: 컬링 컴퓨트는 "이 배치의 인스턴스는 어디서 시작하나" 를, 정점 셰이더는 모프 · 정점 풀 오프셋을 읽는다.
        _listScratchBatchInfo.resize( argsCount );
        _listMultiPassSortBatch.clear();
        // 압축 구간은 묶은 그리기(멀티 드로우)를 개수 버퍼로 줄인다. 개수 버퍼가 없는 백엔드(DX11 · WebGPU · drawIndirectCount 가 없는 Vulkan)는 상한만큼 모두 그려 줄어드는 것이 없다.
        const RHICapabilities caps = pDevice->getCapabilities();
        if ( caps._bMultiDrawIndirect != SW_FALSE && caps._bDrawIndirectCount != SW_FALSE )
        {
            collectCompactSegments( vector_reference<const GPUMeshBatch>( _snapshot.getAllBatches() ), vector_reference<const GPUMeshBatchBinding>( std::as_const( _listBatchBinding ) ),
                                    static_cast<uint32>( _snapshot.getOpaqueBatches().size() ), _listCompactSegmentCount );
        }
        else
        {
            _listCompactSegmentCount.assign( argsCount, 0u );
        }
        _bHasCompactSegments = VectorUtil::allOf( _listCompactSegmentCount, []( uint32 count )
        { return count == 0; } )
                                 ? SW_FALSE
                                 : SW_TRUE;
        uint32 compactHead   = constant::InvalidIndex::kUint32;
        uint32 compactEnd    = 0;
        for ( uint32 argumentIndex = 0; argumentIndex < argsCount; ++argumentIndex )
        {
            const GPUMeshBatch&        infoBatch                      = _snapshot.getAllBatches()[argumentIndex];
            const GPUMeshBatchBinding& infoBinding                    = _listBatchBinding[argumentIndex];
            _listScratchBatchInfo[argumentIndex]._instanceBase        = infoBatch._instanceBase;
            _listScratchBatchInfo[argumentIndex]._instanceCount       = infoBatch._instanceCount;
            _listScratchBatchInfo[argumentIndex]._visibleBase         = infoBatch._visibleBase;
            _listScratchBatchInfo[argumentIndex]._lodLevelCount       = infoBatch._lodLevelCount;
            _listScratchBatchInfo[argumentIndex]._lodError            = infoBatch._lodError;
            _listScratchBatchInfo[argumentIndex]._morphVertexBase     = infoBinding._morphVertexBase;
            _listScratchBatchInfo[argumentIndex]._baseVertex          = infoBinding._baseVertex;
            _listScratchBatchInfo[argumentIndex]._vertexAnimationBase = infoBinding._vertexAnimationBase;
            const Mesh* pBatchMesh                                    = infoBatch._mesh.get();
            const bool  bHasBounds                                    = pBatchMesh != nullptr && pBatchMesh->getVertexCount() > 0;
            // 동적 메시의 경계는 이 프레임 벌의 것이다(Mesh 의 값은 게임 스레드가 다음 프레임으로 고치고 있어 읽지 않는다).
            const GPUDynamicMesh* pDynamic = _snapshot.findDynamicMesh( pBatchMesh );
            float3                center{};
            float3                extent{};
            float32               radius = 0.0f;
            if ( pDynamic != nullptr )
            {
                const MeshBounds& bounds = pDynamic->_pVertices->_bounds;
                center                   = bounds._center;
                extent                   = ( bounds._max - bounds._min ) * 0.5f;
                radius                   = bounds._radius;
            }
            else if ( bHasBounds )
            {
                center = pBatchMesh->getLocalBoundsCenter();
                extent = ( pBatchMesh->getLocalBoundsMax() - pBatchMesh->getLocalBoundsMin() ) * 0.5f;
                radius = pBatchMesh->getBoundingRadius();
            }
            _listScratchBatchInfo[argumentIndex]._localBoundsCenter = center;
            _listScratchBatchInfo[argumentIndex]._localBoundsRadius = radius;
            _listScratchBatchInfo[argumentIndex]._localBoundsExtent = extent;
            _listScratchBatchInfo[argumentIndex]._uvDensity         = pBatchMesh != nullptr ? pBatchMesh->getUVDensity() : 0.0f;
            _listScratchBatchInfo[argumentIndex]._meanEdgeLength    = pBatchMesh != nullptr ? pBatchMesh->getMeanEdgeLength() : 0.0f;
            // 컬링 압축은 배치 안 차례를 그리는 차례대로 지킨다(gpu_cull.hlsl 차례 보존 압축). 깊이가 비트까지 같은 화소(기본 패스 LessEqual · 프리패스 뒤 Equal —
            // 맞닿은 같은 메시 인스턴스)는 나중에 그린 인스턴스가 이기므로 원자 연산 차례로 모으면 그림이 실행마다 흔들린다. 투명은 압축 뒤 GPU 가 뷰의 정렬 순번으로
            // 다시 정렬하고 차례를 칸으로 바꾼다(추가 뷰는 순번이 주 시점과 다르다). 한 워크그룹에 안 담기는 큰 배치는 여러 디스패치로 정렬한다.
            GPUBatchSortMode sortMode = GPUBatchSortMode::None;
            if ( infoBatch._blendMode == BlendMode::Transparent )
                sortMode = ( infoBatch._instanceCount <= kGPUSortMaxElements ) ? GPUBatchSortMode::OneGroup : GPUBatchSortMode::MultiPass;
            if ( sortMode == GPUBatchSortMode::MultiPass )
                _listMultiPassSortBatch.push_back( MultiPassSortBatch{ argumentIndex, infoBatch._instanceCount } );
            _listScratchBatchInfo[argumentIndex]._sortMode = static_cast<uint32>( sortMode );
            if ( _listCompactSegmentCount[argumentIndex] != 0 )
            {
                compactHead = argumentIndex;
                compactEnd  = argumentIndex + _listCompactSegmentCount[argumentIndex];
            }
            _listScratchBatchInfo[argumentIndex]._compactHead  = argumentIndex < compactEnd ? compactHead : constant::InvalidIndex::kUint32;
            _listScratchBatchInfo[argumentIndex]._compactCount = _listCompactSegmentCount[argumentIndex];
        }
        // 배치 표는 부를 때마다 통째로 올린다.
        if ( _batchInfo.ensureCapacity( pDevice, static_cast<uint32>( sizeof( GPUBatchInfo ) ), argsCount, kRHIStructuredReadUsage, true, false, nullptr ) == false )
            return RHISubmitResult::Rejected;
        return _batchInfo.upload( phase, _listScratchBatchInfo.data(), argsCount * static_cast<uint32>( sizeof( GPUBatchInfo ) ) );
    }

    bool GPUScene::isMeshletBatch( uint32 batchIndex ) const
    {
        const GPUMeshBatch&        batch     = _snapshot.getAllBatches()[batchIndex];
        const GPUMeshBatchBinding& binding   = _listBatchBinding[batchIndex];
        const Mesh*                pMesh     = batch._mesh.get();
        const bool                 bDrawable = pMesh != nullptr && batch.hasDrawSlots() && binding.hasGeometry() && binding._bDeformRefused == SW_FALSE;
        if ( bDrawable == false || MeshletSet::isEligible( *pMesh ) == false )
            return false;
        // 머티리얼이 켜야 한다 — 정점을 옮기거나 뒷면을 그리는 셰이더는 경계 · 원뿔이 틀려 define 규칙이 막는다(MaterialPermutation).
        const GPUShaderPermutation* pPermutation = batch._shaderPermutation == kInvalidShaderPermutation ? nullptr : findShaderPermutation( batch._shaderPermutation );
        return pPermutation != nullptr && MaterialPermutation::hasDefineName( pPermutation->_listDefine, kMaterialMeshletCullingDefine );
    }

    RHISubmitResult GPUScene::rebuildMeshletJobs( const RHIUploadPhase& phase )
    {
        IRHIDevice* const pDevice = &phase.getDevice();
        _meshletCulling.clear();
        _bMeshletPending                 = SW_FALSE;
        const RHICapabilities caps       = pDevice->getCapabilities();
        const bool            bByCount   = caps._bMultiDrawIndirect != SW_FALSE && caps._bDrawIndirectCount != SW_FALSE;
        const bool            bRequested = _bMeshletCulling != SW_FALSE && _bGPUIndirectCountsRequested != SW_FALSE;
        if ( bRequested && bByCount )
        {
            const uint32 opaqueCount = static_cast<uint32>( _snapshot.getOpaqueBatches().size() );
            for ( uint32 batchIndex = 0; batchIndex < opaqueCount; ++batchIndex )
            {
                if ( isMeshletBatch( batchIndex ) == false )
                    continue;
                const GPUMeshBatch&   batch      = _snapshot.getAllBatches()[batchIndex];
                const MeshRenderData& renderData = batch._mesh->getRenderData();
                if ( renderData.isRHIValid() == false )
                {
                    // 업로드 큐가 올리는 중인 메시만 다시 본다. 렌더 스레드가 만들다 실패한 메시는 다시 시도해도 같다.
                    if ( _snapshot._bMeshesCreatedBeforeHandoff == SW_TRUE )
                        _bMeshletPending = SW_TRUE;
                    continue;
                }
                // 상한을 넘는 배치는 배치 단위 인자로 그린다(그림은 같다).
                (void)_meshletCulling.tryAddJob( batchIndex, batch._visibleCapacity, batch._sectionFirstIndex, renderData.getMeshlets().find( batch._sectionFirstIndex, batch._indexCount ) );
            }
        }
        applyMeshletJobs();

        const vector<shadermath::GPUMeshlet>& listMeshlet = _meshletCulling.getMeshlets();
        if ( listMeshlet.empty() )
            return RHISubmitResult::Accepted;
        const uint32    count  = static_cast<uint32>( listMeshlet.size() );
        const uint32    stride = static_cast<uint32>( sizeof( shadermath::GPUMeshlet ) );
        RHISubmitResult result = RHISubmitResult::Rejected;
        if ( _meshletBuffer.ensureCapacity( pDevice, stride, count, kRHIStructuredReadUsage, true, false, nullptr ) )
            result = _meshletBuffer.upload( phase, listMeshlet.data(), count * stride );
        // 못 올린 meshlet 으로 인자를 만들면 남은 옛 값이 범위를 가리킨다 — 이번 표는 배치 단위로 그린다.
        if ( result != RHISubmitResult::Accepted )
        {
            _meshletCulling.clear();
            applyMeshletJobs();
        }
        return result;
    }

    void GPUScene::applyMeshletJobs()
    {
        for ( GPUMeshBatchBinding& binding : _listBatchBinding )
        {
            binding._meshletJob = constant::InvalidIndex::kUint32;
        }
        const vector<GPUMeshletCulling::DrawJob>& listJob = _meshletCulling.getJobs();
        for ( uint32 jobIndex = 0; jobIndex < static_cast<uint32>( listJob.size() ); ++jobIndex )
        {
            const uint32 batchIndex = listJob[jobIndex]._batchIndex;
            if ( batchIndex < _listBatchBinding.size() )
                _listBatchBinding[batchIndex]._meshletJob = jobIndex;
        }
    }

    void GPUScene::collectCompactSegments( vector_reference<const GPUMeshBatch> listBatch, vector_reference<const GPUMeshBatchBinding> listBinding, uint32 opaqueCount,
                                           vector<uint32>& outListSegmentCount )
    {
        const uint32 batchCount = static_cast<uint32>( listBatch.size() );
        outListSegmentCount.assign( batchCount, 0u );
        // 그릴 수 있는 배치만 잇는다 — 그리지 않는 배치(변형 풀이 거절 · 기하 없음)의 인자가 구간에 들면 패스가 거른 것을 그린다.
        // meshlet 이 맡은 배치는 제 meshlet 인자로 그려 구간에 들지 않는다.
        const auto isDrawable = [&listBatch, &listBinding]( uint32 index )
        {
            const GPUMeshBatchBinding& binding = listBinding[index];
            return binding.hasGeometry() && listBatch[index].hasDrawSlots() && binding._bDeformRefused == SW_FALSE && binding._meshletJob == constant::InvalidIndex::kUint32;
        };
        const auto isSameSegment = [&listBatch, &listBinding]( uint32 head, uint32 other )
        {
            const GPUMeshBatch&    headBatch   = listBatch[head];
            const GPUMeshBatch&    otherBatch  = listBatch[other];
            const MeshVertexFormat headFormat  = headBatch._mesh != nullptr ? headBatch._mesh->getVertexFormat() : MeshVertexFormat::Packed;
            const MeshVertexFormat otherFormat = otherBatch._mesh != nullptr ? otherBatch._mesh->getVertexFormat() : MeshVertexFormat::Packed;
            return headBatch._shaderPermutation == otherBatch._shaderPermutation && headBatch._bReverseCulling == otherBatch._bReverseCulling && headFormat == otherFormat &&
                   headBatch._bStaticShadowCaster == otherBatch._bStaticShadowCaster && listBinding[head]._vertexBuffer == listBinding[other]._vertexBuffer &&
                   GPUMeshBatchBinding::findMaterialBindingBreak( listBinding[head], listBinding[other], false ) == DrawGroupBreak::None;
        };
        uint32 head = 0;
        while ( head < batchCount )
        {
            uint32 end = head + 1u;
            if ( isDrawable( head ) )
            {
                const uint32 limit          = MathUtil::min( head < opaqueCount ? opaqueCount : batchCount, head + kMaxCompactSegment );
                const auto   extendsSegment = [&]( uint32 index )
                { return isDrawable( index ) && isSameSegment( head, index ); };
                while ( end < limit && extendsSegment( end ) )
                {
                    ++end;
                }
                if ( end - head >= kMinCompactSegment )
                    outListSegmentCount[head] = end - head;
            }
            head = end;
        }
    }

    bool GPUScene::isCompactSegmentSpan( const vector<uint32>& listSegmentCount, uint32 first, uint32 count )
    {
        const uint32 end           = first + count;
        const auto   isSegmentHead = [&listSegmentCount]( uint32 index )
        { return index < listSegmentCount.size() && listSegmentCount[index] != 0; };
        while ( first < end && isSegmentHead( first ) )
        {
            first += listSegmentCount[first];
        }
        return count > 0 && first == end;
    }

    void GPUScene::collectSortStages( uint32 count, vector<GPUSortStep>& outListStage )
    {
        constexpr uint32 kThreadsPerBlock = kGPUSortMaxElements / 2u; // 그룹 하나가 블록 하나(스레드 하나가 쌍 하나)
        const uint32     blockThreads     = MathUtil::divideAndRoundUp<uint32>( count, kGPUSortMaxElements ) * kThreadsPerBlock;
        outListStage.clear();
        outListStage.push_back( GPUSortStep{ GPUSortStepType::Block, 0, blockThreads } );
        const uint32 sortLength = MathUtil::max( kGPUSortMaxElements, MathUtil::roundUpToPowerOfTwo( count ) );
        for ( uint32 blockSize = kGPUSortMaxElements << 1u; blockSize <= sortLength; blockSize <<= 1u )
        {
            outListStage.push_back( GPUSortStep{ GPUSortStepType::Flip, blockSize, sortLength >> 1u } );
            for ( uint32 distance = blockSize >> 2u; distance >= kGPUSortMaxElements; distance >>= 1u )
            {
                outListStage.push_back( GPUSortStep{ GPUSortStepType::Distance, distance, sortLength >> 1u } );
            }
            outListStage.push_back( GPUSortStep{ GPUSortStepType::Merge, 0, blockThreads } );
        }
        outListStage.push_back( GPUSortStep{ GPUSortStepType::Resolve, 0, count } );
    }

    uint32 GPUScene::computeStartInstance( const GPUMeshBatch& batch ) const
    {
        return ( _bGPUFillsIndirectCounts != SW_FALSE ) ? batch._visibleBase : batch._instanceBase;
    }

    void GPUScene::populateIndirectCommands( uint32 argsCount )
    {
        // 압축 구간이 있으면 [배치 수, 3 × 배치 수)에 모은 인자 · 개수 자리가 이어진다 — 0 으로 올려 컬링이 돌지 않은 슬롯이 앞 표의 인자를 그리지 않게 한다.
        // 끝의 원소 하나는 컬링 통계 자리다(`getCullStatsArgumentIndex` — 그리기는 읽지 않는다).
        _listScratchIndirectCommand.assign( getCullStatsArgumentIndex() + 1u, RHIDrawIndexedIndirectCommand{} );
        for ( uint32 argumentIndex = 0; argumentIndex < argsCount; ++argumentIndex )
        {
            RHIDrawIndexedIndirectCommand& cmd = _listScratchIndirectCommand[argumentIndex];
            cmd._indexCountPerInstance         = _snapshot.getAllBatches()[argumentIndex]._indexCount;
            // 컬링 컴퓨트가 개수를 만드는 배치는 0 에서 시작해야 한다. InterlockedAdd 로 보이는 것만 센다.
            // 컬링이 아예 없을 때는 CPU 가 센 개수를 그대로 쓴다.
            cmd._instanceCount = _bGPUFillsIndirectCounts != SW_FALSE ? 0u : _snapshot.getAllBatches()[argumentIndex]._instanceCount;
            // 인덱스 풀 안의 시작과 메시의 정점 풀 시작. 인덱스는 메시 안 번호다(SV_VertexID 가 baseVertex 를 포함하는지는 API 마다 다르다: binding.hlsli).
            cmd._startIndexLocation = _listBatchBinding[argumentIndex]._firstIndex;
            cmd._baseVertexLocation = static_cast<int32>( _listBatchBinding[argumentIndex]._baseVertex );
            // 배치의 가시 구간 시작. 인스턴스 슬롯 스트림(슬롯 1)의 원소를 그만큼 건너뛴다. 셰이더는 SV_InstanceID 를 쓰지 않으므로
            // "SPIR-V InstanceIndex 는 포함하고 DX 는 안 한다" 는 차이에 기대지 않는다. 입력 어셈블러의 인스턴스 스텝
            // 스트림은 네 API 모두 startInstance 부터 읽는다.
            // 컬링이 도는 프레임은 슬롯 스트림이 가시 목록을 읽으므로 시작은 가시 구간의 시작이고, 컬링이 없으면 슬롯이 곧 인스턴스 번호라 인스턴스 구간의 시작이다.
            cmd._startInstanceLocation = computeStartInstance( _snapshot.getAllBatches()[argumentIndex] );
        }
    }

    void GPUScene::ensureInstanceSlotStream( IRHIDevice* pDevice, uint32 slotCount )
    {
        // 인스턴스 슬롯 스트림: 항등 배열이다. 가시 칸 수(`GPUSceneSnapshot::getVisibleSlotCount`)만큼 커지면 다시 만든다.
        if ( _instanceSlotStreamCapacity >= slotCount && _instanceSlotStream.isValid() )
            return;
        const uint32   capacity = MathUtil::max( slotCount, GPUSceneInternal::kMinSlotCapacity );
        vector<uint32> listSlot( capacity );
        for ( uint32 slotIndex = 0; slotIndex < capacity; ++slotIndex )
        {
            listSlot[slotIndex] = slotIndex;
        }
        const bool bCreated         = _instanceSlotStream.createVertex( *pDevice, listSlot.data(), capacity * static_cast<uint32>( sizeof( uint32 ) ) );
        _instanceSlotStreamCapacity = bCreated ? capacity : 0;
        if ( bCreated == false )
            SW_LOG_ERROR_ID( "GPUScene.FailedCreateInstanceSlot", "Failed to create the instance slot stream (%# instances) - scene draws cannot find their instances.", capacity );
    }

    RHISubmitResult GPUScene::uploadIndirectArgs( const RHIUploadPhase& phase, uint32 argsCount )
    {
        IRHIDevice* const pDevice = &phase.getDevice();
        // 간접 인자는 슬롯마다 구간이 따로다. 슬롯마다 개수가 다르게 나오기 때문이다.
        constexpr RHIBufferUsage kArgsUsage =
            RHIBufferUsage::UnorderedAccess | RHIBufferUsage::IndirectArgs | RHIBufferUsage::Raw | RHIBufferUsage::ShaderResource;
        SW_ASSERT( _listScratchIndirectCommand.size() >= argsCount );
        fillSlotArgs();
        // 슬롯 구간 뒤에 meshlet 인자 구간(뷰마다 한 벌)을 0 으로 잇는다(컬링 컴퓨트가 채운다).
        const uint32 elementCount = getMeshletArgsBase( GPUMeshletCulling::kViewCount );
        _listScratchSlotArgument.resize( elementCount );
        if ( _cullArgs.ensureCapacity( pDevice, static_cast<uint32>( sizeof( RHIDrawIndexedIndirectCommand ) ), elementCount, kArgsUsage, false, true, _listScratchSlotArgument.data() ) == false )
            return RHISubmitResult::Rejected;
        return _cullArgs.upload( phase, _listScratchSlotArgument.data(), elementCount * static_cast<uint32>( sizeof( RHIDrawIndexedIndirectCommand ) ) );
    }

    void GPUScene::fillSlotArgs()
    {
        const uint32 perSlot      = static_cast<uint32>( _listScratchIndirectCommand.size() );
        const uint32 batchCount   = MathUtil::min( static_cast<uint32>( _snapshot.getAllBatches().size() ), perSlot );
        const bool   bSlotOffsets = _bGPUFillsIndirectCounts != SW_FALSE; // CPU 개수 길은 차례 → 칸 목록 하나를 모든 슬롯이 읽는다(`computeStartInstance`)
        _cullLayout._argsPerSlot  = perSlot;
        _listScratchSlotArgument.resize( _cullLayout.getArgsCount() );
        for ( uint32 slot = 0; slot < _cullLayout._slotCount; ++slot )
        {
            RHIDrawIndexedIndirectCommand* pSlotArgs = _listScratchSlotArgument.data() + _cullLayout.getArgsBase( slot );
            Memory::copy( pSlotArgs, _listScratchIndirectCommand.data(), perSlot * sizeof( RHIDrawIndexedIndirectCommand ) );
            if ( bSlotOffsets == false )
            {
                // 컬링이 없는 길에서 거르는 슬롯은 자기 (패스, 레이어) 목록의 배치 구간을 그린다.
                const vector_reference<const CPUFilteredSlots::Range> listRange = _cpuFiltered.findSlotRanges( slot );
                if ( listRange.size() != batchCount )
                    continue;
                for ( uint32 argumentIndex = 0; argumentIndex < batchCount; ++argumentIndex )
                {
                    pSlotArgs[argumentIndex]._startInstanceLocation = listRange[argumentIndex]._start;
                    pSlotArgs[argumentIndex]._instanceCount         = listRange[argumentIndex]._count;
                }
                continue;
            }
            // 배치 인자만 옮긴다. 압축 구간 · 통계 칸은 0 이고 압축 커널이 옮긴 배치 인자를 베낀다.
            const uint32 visibleBase = _cullLayout.getVisibleBase( slot );
            for ( uint32 argumentIndex = 0; argumentIndex < batchCount; ++argumentIndex )
            {
                pSlotArgs[argumentIndex]._startInstanceLocation += visibleBase;
            }
        }
    }

    RHISubmitResult GPUScene::uploadCPUIndirectCounts( IRHIDevice* pDevice )
    {
        const uint32 argsCount      = static_cast<uint32>( _snapshot.getAllBatches().size() );
        const bool   bNothingToFill = pDevice == nullptr || argsCount == 0 || _listScratchBatchInfo.size() < argsCount;
        if ( bNothingToFill )
            return RHISubmitResult::Accepted;
        // 컬링 여부가 바뀌었으니 개수와 시작을 populateIndirectCommands 와 같은 규칙으로 다시 정한다 — 예전 길은 GPU 개수(0)를 그대로 올려 이 뷰들이 빈 화면이었다.
        populateIndirectCommands( argsCount );
        fillSlotArgs();
        if ( _cullArgs._buffer == nullptr || _cullArgs._capacityElements < _cullLayout.getArgsCount() )
            return RHISubmitResult::Rejected;
        return pDevice->updateBuffer( _cullArgs._buffer, _listScratchSlotArgument.data(), _cullLayout.getArgsCount() * static_cast<uint32>( sizeof( RHIDrawIndexedIndirectCommand ) ) );
    }

    void GPUScene::setCullSlots( const vector<GPUCullSlotVisibility>& listSlot )
    {
        // 주 시점의 두 슬롯이 없으면 슬롯을 나누는 쪽이 어긋났다. 모자란 칸을 기본값으로 채우면 패스 · 레이어 필터가 꺼진 채 그려진다.
        if ( SW_ENSURE( listSlot.size() >= kCullSlotsPerView, "Cull slot plan has %# slots - the main view needs %#", listSlot.size(), kCullSlotsPerView ) == false )
            return;
        const uint32 count = static_cast<uint32>( listSlot.size() );
        if ( count != _cullLayout._slotCount )
        {
            // 버퍼는 모든 슬롯이 함께 쓰는 하나라 슬롯 수가 줄어도 놓지 않는다. 새 슬롯의 구간은 다음 업로드가 만들므로 스냅샷이 그대로여도 다시 올리게 한다.
            _cullLayout._slotCount = count;
            _listLODStateUndefined.resize( count, SW_TRUE );
            _snapshot._bCPUDirty = SW_TRUE;
        }
        bool bSame = _listSlotVisibility.size() == listSlot.size();
        for ( uint32 slot = 0; bSame && slot < count; ++slot )
        {
            bSame = _listSlotVisibility[slot] == listSlot[slot];
        }
        if ( bSame )
            return;
        _listSlotVisibility = listSlot;
        // GPU 컬링은 디스패치마다 읽으므로 다시 올릴 것이 없다. 컬링이 없는 길만 목록을 다시 거른다.
        if ( _bGPUFillsIndirectCounts == SW_FALSE )
            _cpuFiltered.markDirty();
    }

    const GPUCullSlotVisibility& GPUScene::getCullSlotVisibility( uint32 cullViewIndex ) const
    {
        // 슬롯 수와 값 목록은 `setCullSlots` 한 호출이 함께 정하므로 범위 밖은 슬롯 번호를 잘못 센 것이다(언리얼 FGPUScene 의 프리미티브 id 검사 자리).
        SW_CHECK_INDEX( cullViewIndex, _listSlotVisibility.size() );
        return _listSlotVisibility[cullViewIndex];
    }

    void GPUScene::setIndirectCountsFilledByGPU( bool bByGPU )
    {
        const uint8 value = bByGPU ? 1u : 0u;
        if ( _bGPUIndirectCountsRequested == value )
            return;
        _bGPUIndirectCountsRequested = value;
        // 간접 인자의 내용이 달라지므로 다음 upload 가 반드시 다시 올려야 한다.
        _snapshot._bCPUDirty = SW_TRUE;
    }

    void GPUScene::releaseGPU( IRHIDevice* pDevice )
    {
        if ( pDevice == nullptr )
            return;
        _materialGroupBuffers.release( pDevice );
        for ( GPUMeshBatchBinding& gpu : _listBatchBinding )
        {
            gpu._materialBuffer = nullptr;
            gpu._materialSRV    = kInvalidDescriptorIndex;
            gpu._vertexBuffer   = nullptr; // 아래에서 풀을 놓는다. 다음 upload 가 다시 정한다
            gpu._indexBuffer    = nullptr;
            gpu._baseVertex     = 0;
            gpu._firstIndex     = 0;
        }
        // 슬롯이 뷰 등록 해제와 버퍼 파괴를 순서까지 맞춰 처리한다. 손으로 풀어 쓰면 뷰 하나를 빠뜨려도 컴파일은 통과한다.
        _instances.release( pDevice );
        _instanceOrder.release( pDevice );
        _slotBuffer.getDirtySlots().markFullUpload(); // 버퍼를 다시 만들면 전체를 올린다
        _bInstanceOrderUploadPending = SW_TRUE;       // 차례 목록도 다시 올린다
        _pUploadedInstanceOrder.reset();
        _batchInfo.release( pDevice );
        _meshletBuffer.release( pDevice );
        _meshletCulling.clear();
        _bMeshletPending = SW_FALSE;
        _previousInstanceWorlds.release( pDevice );
        _motionHistory.getDirtySlots().markFullUpload(); // 버퍼를 다시 만들면 전체를 올린다
        _previousInstanceWorldCount = 0;
        for ( GPUMeshVertexPool& pool : _arrVertexPool )
        {
            pool.release( pDevice );
        }
        _instanceSlotStream.release( pDevice );
        _instanceSlotStreamCapacity = 0;
        _cullVisible.release( pDevice );
        _cullLODState.release( pDevice );
        _cullArgs.release( pDevice );
        _cpuFiltered.release( pDevice );
        _listLODStateUndefined.assign( _listLODStateUndefined.size(), SW_TRUE );
        _bBatchTablesDirty           = SW_TRUE;
        _indirectCommandCount        = 0;
        _snapshot._spinInstanceCount = 0;
        _snapshot._bCPUDirty         = SW_TRUE;
    }

    const GPUViewTransparentOrder* GPUScene::findViewTransparentOrder( uint64 viewID ) const
    {
        return VectorUtil::findBy<&GPUViewTransparentOrder::_viewID>( _snapshot._listViewTransparentOrder, viewID );
    }

    void GPUScene::applyCPUSnapshot( GPUSceneSnapshot& snapshot )
    {
        // 바꿔치기다. 지난 스냅샷의 저장소가 패킷 자리로 돌아가 다음 프레임에 재사용된다(GPUScene.h 참고).
        std::swap( _snapshot, snapshot );
        // 차분(내용 바뀜 · 바뀐 칸)은 지난 스냅샷 기준이다 — 번호가 건너뛰었으면(받지 못한 스냅샷이 있다) 전체로 맞춘다. 칸 사본은 비교만 하므로 같은 칸은 올리지 않는다.
        if ( _snapshot._exportSerial != _appliedExportSerial + 1u )
        {
            _snapshot._bCPUDirty          = SW_TRUE;
            _snapshot._bAllInstancesDirty = SW_TRUE;
        }
        _appliedExportSerial = _snapshot._exportSerial;
        resetBatchBindings();
        // 뷰 패스 고르기가 이번 프레임 값을 보도록 업로드 전에 정한다(업로드는 컬링 칸 수가 정해진 뒤 — 고르기 뒤에 돈다). CPU 내용이 그대로면 지난 값이 맞다.
        // 새 스냅샷이면 바뀐 칸을 칸 순 사본에 받는다 — 움직임 기록이 칸 순 사본을 읽으므로 그 앞이다.
        if ( _snapshot._bCPUDirty != SW_FALSE )
        {
            refreshScreenEffectBatches();
            syncSlotInstances();
        }
        // 움직임 기록은 스냅샷이 그대로인 프레임에도 나아간다(멈춘 물체의 지난 행렬이 이번 것이 되어야 속도가 0 이다).
        advanceMotionHistory();
    }

    void GPUScene::resetBatchBindings()
    {
        // 렌더 쪽 값은 받은 배치마다 기본값에서 다시 채운다 — 예전에 프레임마다 새 배치 사본이 기본값으로 오던 것과 같은 수명이다(배치 목록이 같아도).
        _listBatchBinding.assign( _snapshot.getAllBatches().size(), GPUMeshBatchBinding{} );
    }

    void GPUScene::CPUFilteredSlots::collect( const vector<GPUInstance>& listInstance, const vector<uint32>* pListOrder, uint32 orderCount, vector_reference<const GPUMeshBatch> listBatch,
                                              vector_reference<const GPUCullSlotVisibility> listSlot )
    {
        clear();
        _listSlotKey.assign( listSlot.size(), kUnfiltered );
        _batchCount = static_cast<uint32>( listBatch.size() );
        if ( orderCount == 0 )
            return;
        const uint32 instanceCount = static_cast<uint32>( listInstance.size() );
        const auto   findSlot      = [&]( uint32 order )
        { return pListOrder != nullptr ? ( *pListOrder )[order] : order; };
        // 모든 차례가 함께 가진 비트로 슬롯을 통과시킬 수 있으면(패스 비트와 레이어 하나를 모두가 가진다) 그 슬롯은 거를 것이 없다.
        uint32 commonFlags = ~static_cast<uint32>( GPUInstance::Flag::Empty );
        for ( uint32 order = 0; order < orderCount; ++order )
        {
            const uint32 slot = findSlot( order );
            if ( slot < instanceCount )
                commonFlags &= listInstance[slot]._instanceFlags;
        }
        for ( uint32 slotIndex = 0; slotIndex < static_cast<uint32>( listSlot.size() ); ++slotIndex )
        {
            const GPUCullSlotVisibility& visibility = listSlot[slotIndex];
            if ( visibility.isVisible( commonFlags ) )
                continue;
            uint32 key = 0;
            while ( key < _listKey.size() && _listKey[key] != visibility )
            {
                ++key;
            }
            _listSlotKey[slotIndex] = key;
            if ( key < _listKey.size() )
                continue;
            _listKey.push_back( visibility );
            // 첫 열쇠 앞에 차례 → 칸 그대로를 둔다 — 거르지 않는 슬롯은 배치의 인스턴스 시작(차례)으로 이 앞부분을 읽는다.
            if ( _listEntry.empty() )
            {
                _listEntry.reserve( static_cast<size_t>( orderCount ) * 2u );
                for ( uint32 order = 0; order < orderCount; ++order )
                {
                    _listEntry.push_back( findSlot( order ) );
                }
            }
            for ( const GPUMeshBatch& batch : listBatch )
            {
                const uint32 start = static_cast<uint32>( _listEntry.size() );
                const uint32 end   = MathUtil::min( batch._instanceBase + batch._instanceCount, orderCount );
                for ( uint32 order = batch._instanceBase; order < end; ++order )
                {
                    const uint32 slot = findSlot( order );
                    if ( slot < instanceCount && visibility.isVisible( listInstance[slot]._instanceFlags ) )
                        _listEntry.push_back( slot );
                }
                _listKeyBatch.push_back( Range{ start, static_cast<uint32>( _listEntry.size() ) - start } );
            }
        }
    }

    void GPUScene::CPUFilteredSlots::refresh( const RHIUploadPhase& phase, const GPUSceneSnapshot& snapshot, vector_reference<const GPUCullSlotVisibility> listSlot )
    {
        SW_PROFILE_SCOPE( "RT.GPUScene.cpuFilteredLists" );
        collect( snapshot.getInstances(), snapshot._pListInstanceSlot.get(), snapshot.getInstanceOrderCount(), snapshot.getAllBatches(), listSlot );
        if ( _listEntry.empty() )
            return;
        const uint32 count     = static_cast<uint32>( _listEntry.size() );
        const bool   bUploaded = _buffer.ensureCapacity( &phase.getDevice(), static_cast<uint32>( sizeof( uint32 ) ), count, kRHIStructuredReadUsage, true, false, nullptr ) &&
                                 _buffer.upload( phase, _listEntry.data(), count * static_cast<uint32>( sizeof( uint32 ) ) ) == RHISubmitResult::Accepted;
        if ( bUploaded )
            return;
        // 목록을 걸 수 없으면 거르는 슬롯은 그리지 않는다. 마스크 없이 그리면 숨긴 레이어나 그림자를 끈 물체가 보인다. 다음 업로드가 다시 올린다.
        SW_LOG_ERROR_ID( "GPUScene.FailedUploadCPUFilteredList", "Failed to upload the per-slot instance list of the unculled path (%# entries) - filtered cull slots draw nothing this frame", count );
        skipFilteredSlots();
        markDirty();
    }

    void GPUScene::CPUFilteredSlots::skipFilteredSlots()
    {
        _listEntry.clear();
        for ( Range& range : _listKeyBatch )
        {
            range = Range{};
        }
    }

    void GPUScene::CPUFilteredSlots::clear()
    {
        _listEntry.clear();
        _listSlotKey.clear();
        _listKey.clear();
        _listKeyBatch.clear();
        _batchCount = 0;
        _bDirty     = SW_FALSE;
    }

    void GPUScene::CPUFilteredSlots::release( IRHIDevice* pDevice )
    {
        _buffer.release( pDevice );
        clear();
        markDirty();
    }

    vector_reference<const GPUScene::CPUFilteredSlots::Range> GPUScene::CPUFilteredSlots::findSlotRanges( uint32 slot ) const
    {
        const uint32 key = slot < _listSlotKey.size() ? _listSlotKey[slot] : kUnfiltered;
        if ( key == kUnfiltered )
            return {};
        return vector_reference<const Range>( _listKeyBatch ).subspan( static_cast<size_t>( key ) * _batchCount, _batchCount );
    }

    uint32 GPUScene::MaterialGroupBuffers::computeStride( const GPUMaterialGroup& group )
    {
        // 원소 stride 는 셰이더 리플렉션이 준 구조버퍼 원소 크기다(게임 스레드가 맞춘 `Material::getElementStride` 를 사본이 싣는다).
        // 그룹은 (셰이더 경로, stride)별이다. 핫 리로드로 그룹 안의 stride 가 바뀌면 가장 큰 것을 쓴다.
        uint32 stride{ 0 };
        for ( const GPUMaterialGroup::Element& entry : group._listEntry )
        {
            // 레이아웃 오류(오류는 게임 스레드가 남겼다)면 바이트가 비어 stride 에 끼지 않고 원소는 복사되지 않는다. 레거시 MaterialCB 는 stride 0 이지만 바이트가 있다.
            const MaterialRenderSnapshot* pData = entry._binding._data.get();
            if ( pData == nullptr || pData->_bytes.empty() )
                continue;
            stride = MathUtil::max( stride, pData->getBufferElementStride() );
        }
        return stride;
    }

    RHISubmitResult GPUScene::MaterialGroupBuffers::uploadGroup( const RHIUploadPhase& phase, const GPUMaterialGroup& group )
    {
        IRHIDevice* const pDevice = &phase.getDevice();
        // stride 는 셰이더가 선언한 원소 크기 그대로다. DX11 은 SRV 의 구조 stride 가 셰이더 선언(24 등)과 다르면 디버그 레이어가
        // 오류로 잡고, 네 백엔드가 DX 패킹(-fvk-use-dx-layout)으로 같은 stride 를 쓴다. 16 정렬로 키우면 DX11 이 "32 vs 24" 를 낸다.
        const uint32 stride = computeStride( group );
        if ( stride == 0 )
            return RHISubmitResult::Accepted;

        const uint32 elementCount = static_cast<uint32>( group._listEntry.size() );
        const uint32 needBytes    = stride * elementCount;
        GroupBuffer& gpu          = _mapBuffer[group._bufferKey];
        // 모자랄 때만 두 배로 키운다. 주의: "원소 수 × 2" 를 매번 요구하면 16 개를 넘은 뒤로는 머티리얼이 하나 늘 때마다 다시
        // 만든다(용량 34 < 요구 36 → 36, 다음엔 38 …). stride 가 달라지면 슬롯이 알아서 다시 만든다. 구조버퍼의 stride 는 뷰에 박혀 있어
        // 셰이더 선언과 달라지면 안 된다.
        const bool   bFits            = ( gpu._slot._buffer != nullptr ) && ( gpu._slot._elementSize == stride ) && ( gpu._slot._capacityElements >= elementCount );
        const uint32 capacityElements = bFits ? gpu._slot._capacityElements : MathUtil::max( elementCount * 2u, kMinElementCount );
        const bool   bRecreate        = ( bFits == false );
        if ( gpu._slot.ensureCapacity( pDevice, stride, capacityElements, kRHIStructuredReadUsage, true, false, nullptr ) == false )
        {
            SW_LOG_ERROR_ONCE_ID( "GPUScene.FailedCreateMaterialData", "Failed to create the material data buffer (%#, stride %#, %# elements).", group._shaderPath.c_str(), stride, elementCount );
            return RHISubmitResult::Rejected;
        }
        // 원소 하나의 바이트를 stride 칸에 놓는다(짧으면 뒤는 0 — 레이아웃 오류로 빈 사본도 0 칸이다).
        auto packElement = [stride]( const MaterialRenderSnapshot* pData, uint8* pDestination )
        {
            Memory::set( pDestination, 0u, stride );
            if ( pData == nullptr )
                return;
            const uint32 copy = MathUtil::min( stride, static_cast<uint32>( pData->_bytes.size() ) );
            if ( copy > 0 )
                Memory::copy( pDestination, pData->_bytes.data(), copy );
        };

        // 버퍼 · stride · 원소 수가 그대로면 사본이 바뀐 원소만 거울에 고치고 그 칸만 올린다(머티리얼 수가 아니라 바뀐 수에 비례).
        // 원소 안의 바뀐 바이트만 올리지 않는다 — D3D11 은 구조 버퍼의 부분 갱신이 온전한 구조체가 아니면 버린다
        // (https://microsoft.github.io/DirectX-Specs/d3d/archive/D3D11_3_FunctionalSpec.htm 의 구조 버퍼 갱신 절).
        const bool bIncremental = bRecreate == false && gpu._lastBytes.size() == needBytes && gpu._listUploadedData.size() == elementCount;
        if ( bIncremental )
        {
            _listScratchByte.resize( stride );
            _listScratchRegion.clear();
            uint32 uploadedCount = 0;
            for ( uint32 element = 0; element < elementCount; ++element )
            {
                const shared_ptr<const MaterialRenderSnapshot>& data = group._listEntry[element]._binding._data;
                if ( data == gpu._listUploadedData[element] )
                    continue;
                gpu._listUploadedData[element] = data;
                packElement( data.get(), _listScratchByte.data() );
                uint8* const pMirror = gpu._lastBytes.data() + static_cast<size_t>( element ) * stride;
                if ( Memory::compare( pMirror, _listScratchByte.data(), stride ) == 0 )
                    continue; // 새 사본이지만 바이트가 같다(예: 텍스처 슬롯만 다시 맞춤)
                Memory::copy( pMirror, _listScratchByte.data(), stride );
                ++uploadedCount;
                const uint32 offset = element * stride;
                RHIStructuredBuffer::appendDirtyRegion( _listScratchRegion, RHIBufferCopyRegion{ offset, offset, stride } ); // 가까운 원소는 한 조각으로 붙는다
            }
            SW_PROFILE_COUNT( "RT.GPUScene.materialElementsUploaded", uploadedCount );
            // 못 올렸으면 거울을 버린다. 다음 호출이 통째로 짓고 다시 낸다.
            const RHISubmitResult regionResult = gpu._slot.uploadDirtyRegions( phase, gpu._lastBytes.data(), static_cast<uint32>( gpu._lastBytes.size() ), _listScratchRegion );
            if ( regionResult != RHISubmitResult::Accepted )
                gpu._lastBytes.clear();
            return regionResult;
        }

        // 처음 · 다시 만든 버퍼 · stride 나 원소 수가 바뀐 그룹은 통째로 짓는다. 바이트가 지난 업로드와 같으면 올리지 않는다.
        _listScratchByte.assign( needBytes, 0 );
        gpu._listUploadedData.resize( elementCount );
        for ( uint32 element = 0; element < elementCount; ++element )
        {
            gpu._listUploadedData[element] = group._listEntry[element]._binding._data;
            packElement( gpu._listUploadedData[element].get(), _listScratchByte.data() + static_cast<size_t>( element ) * stride );
        }
        const bool bChanged = bRecreate || gpu._lastBytes.size() != needBytes || Memory::compare( gpu._lastBytes.data(), _listScratchByte.data(), needBytes ) != 0;
        if ( bChanged == false )
            return RHISubmitResult::Accepted;
        const RHISubmitResult result = gpu._slot.upload( phase, _listScratchByte.data(), needBytes );
        if ( result == RHISubmitResult::Accepted )
            gpu._lastBytes.assign( _listScratchByte.begin(), _listScratchByte.begin() + needBytes );
        else
            gpu._lastBytes.clear();
        return result;
    }

    void GPUScene::MaterialGroupBuffers::bind( const vector<GPUMaterialGroup>& listGroup, const vector<GPUMeshBatch>& listBatch, vector<GPUMeshBatchBinding>& inoutListBinding )
    {
        // 그룹당 한 번 풀어 두고, 배치는 인덱스로 집는다.
        // 배치마다 셰이더 경로 문자열로 해시 조회를 하면 그룹은 한둘인데 배치는 수백이라 같은 답을 배치 수만큼
        // 다시 구한다(Release 실측 프레임당 86us, RT 렌더 시간의 12%).
        // 그룹 수만큼만 조회해 표로 만들어 두면 배치 루프는 저장 몇 번으로 끝난다. 표는 멤버라 프레임마다 힙을 만지지 않는다.
        const uint32 groupCount = static_cast<uint32>( listGroup.size() );
        _listScratchResolved.assign( groupCount, ResolvedGroup{} );
        for ( uint32 groupIndex = 0; groupIndex < groupCount; ++groupIndex )
        {
            const GPUMaterialGroup& group = listGroup[groupIndex];
            const auto              it    = _mapBuffer.find( group._bufferKey );
            if ( it == _mapBuffer.end() )
                continue;
            _listScratchResolved[groupIndex]._buffer       = it->second._slot._buffer;
            _listScratchResolved[groupIndex]._srv          = it->second._slot._srv;
            _listScratchResolved[groupIndex]._elementCount = static_cast<uint32>( group._listEntry.size() );
        }

        for ( size_t batchIndex = 0; batchIndex < listBatch.size(); ++batchIndex )
        {
            const GPUMeshBatch&  batch = listBatch[batchIndex];
            GPUMeshBatchBinding& gpu   = inoutListBinding[batchIndex];
            gpu._materialBuffer        = nullptr;
            gpu._materialSRV           = kInvalidDescriptorIndex;
            gpu._materialCount         = 0;
            if ( batch._materialGroup == kInvalidMaterialGroup || batch._materialGroup >= groupCount )
                continue;
            const ResolvedGroup& resolved = _listScratchResolved[batch._materialGroup];
            gpu._materialBuffer           = resolved._buffer;
            gpu._materialSRV              = resolved._srv;
            gpu._materialCount            = resolved._elementCount;
        }
    }

    void GPUScene::MaterialGroupBuffers::upload( const RHIUploadPhase& phase, shared_ptr<const vector<GPUMaterialGroup>> pListGroup )
    {
        // 게임 스레드는 공유 중인 목록을 베껴 고친다(`GPUSceneSnapshot::getMutableMaterialGroups`) — 지난번 올린 목록과 같은 객체면 어느 원소도 바뀌지 않았다.
        // 지난 목록을 붙들고 있어 주소가 다시 쓰이지 않고, 게임 스레드도 이 목록을 제자리에서 고치지 않는다.
        if ( pListGroup == _pListUploaded )
            return;
        RHISubmitResult result = RHISubmitResult::Accepted;
        if ( pListGroup != nullptr )
        {
            for ( const GPUMaterialGroup& group : *pListGroup )
            {
                if ( group._listEntry.empty() )
                    continue;
                result = RHIBusyRetry::mergeSubmitResults( result, uploadGroup( phase, group ) );
            }
        }
        // 한 그룹이라도 못 올렸으면 목록을 "올린 것" 으로 닫지 않는다. 닫으면 값이 바뀌기 전까지 다시 내지 않아 낡은 버퍼로 그린다.
        if ( result == RHISubmitResult::Accepted )
            _pListUploaded = std::move( pListGroup );
        else
            _pListUploaded.reset();
    }

    void GPUScene::MaterialGroupBuffers::release( IRHIDevice* pDevice )
    {
        for ( auto& pair : _mapBuffer )
        {
            pair.second._slot.release( pDevice );
        }
        _mapBuffer.clear();
        _pListUploaded.reset(); // 버퍼를 놓았다 — 다음 업로드가 목록이 같아도 다시 올린다
    }
} // namespace sw
