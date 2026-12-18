#include "pch.h"

#include "Engine/Renderer/Scene/GPUVertexAnimationPool.h"

#include "Core/Log/Logger.h"
#include "Core/Math/BitUtil.h"
#include "Core/Memory/Memory.h"

#include "Engine/Graphics/Mesh/Mesh.h"
#include "Engine/Graphics/Mesh/MeshVertexAnimation.h"
#include "Engine/Graphics/RHI/IRHIDevice.h"
#include "Engine/Graphics/RHI/RHIUploadPhase.h"
#include "Engine/Graphics/Shader/Binding/ShaderBindingSlots.h"

namespace sw
{
    void GPUVertexAnimationPool::uploadEntry( const RHIUploadPhase& phase, const MeshVertexAnimation& animation, uint32 base )
    {
        vector<uint32> listWord( shaderslot::kVertexAnimationHeaderWords + animation._listFrameVertex.size() * shaderslot::kVertexAnimationWordsPerElement );
        // 머리 단어: 셰이더(InstanceData::computeVertexAnimationElements · VertexAnimation::computePosition)가 프레임 수, 프레임율, 정점 수, 반복, 위치 경계를 여기서 읽는다.
        const uint32 arrHeader[shaderslot::kVertexAnimationHeaderWords] = {
            animation._frameCount,
            BitUtil::floatToBits( animation._framesPerSecond ),
            animation._vertexCount,
            animation._loopMode == LoopMode::Loop ? 1u : 0u,
            BitUtil::floatToBits( animation._boundsCenter._x ),
            BitUtil::floatToBits( animation._boundsCenter._y ),
            BitUtil::floatToBits( animation._boundsCenter._z ),
            BitUtil::floatToBits( animation._boundsHalfExtent._x ),
            BitUtil::floatToBits( animation._boundsHalfExtent._y ),
            BitUtil::floatToBits( animation._boundsHalfExtent._z ),
        };
        Memory::copy( listWord.data(), arrHeader, sizeof( arrHeader ) );
        // 원소(8 B)는 리틀 엔디언 단어 둘 그대로다(MeshVertexAnimationElement).
        if ( animation._listFrameVertex.empty() == false )
        {
            Memory::copy( listWord.data() + shaderslot::kVertexAnimationHeaderWords, animation._listFrameVertex.data(),
                          animation._listFrameVertex.size() * sizeof( MeshVertexAnimationElement ) );
        }
        // `Busy` 면 다음 rebuild 가 통째로 다시 꾸려 올린다. `Rejected` 는 다시 내도 거절되므로 집합이 바뀔 때까지 그대로 둔다.
        const RHISubmitResult result = _table.upload( phase, listWord.data(), static_cast<uint32>( listWord.size() * sizeof( uint32 ) ), base * static_cast<uint32>( sizeof( uint32 ) ) );
        if ( result == RHISubmitResult::Rejected )
            SW_LOG_ERROR_ID( "GPUVertexAnimationPool.TableUploadFailed", "Could not upload a vertex animation table (%# words) - its meshes animate wrongly until the pool is rebuilt", static_cast<uint32>( listWord.size() ) );
        _uploadRetry.record( result );
    }

    void GPUVertexAnimationPool::repack( const RHIUploadPhase& phase )
    {
        IRHIDevice* const        pDevice                                 = &phase.getDevice();
        constexpr RHIBufferUsage kUsage                                  = RHIBufferUsage::Structured | RHIBufferUsage::ShaderResource;
        constexpr uint32         arrMinimum[SpanPolicy::kAllocatorCount] = { kMinWordCount };
        constexpr uint32         arrMaximum[SpanPolicy::kAllocatorCount] = { kMaxWordCount };
        // 늘 새 버퍼로 다시 만든다(옛 버퍼는 장치가 프레임 지연으로 놓는다 — 정점 풀 · 모프 풀과 같은 규칙). 크기가 맞는다고 옛 버퍼를 그대로 쓰면 펜스를 기다리던
        // 반납 구간을 0 번부터 바로 덮는다. 평소 길(`placeAdded`)은 그 구간을 펜스가 지난 뒤에만 다시 쓴다. 못 만들면(장치 메모리 부족) 테이블 없이 번호만 나가지 않게
        // 구간 풀이 모든 자리를 지운다. 그 배치들은 그리지 않고, 다음 rebuild 가 다시 시도한다.
        const auto create = [&]( const uint32( &arrCapacity )[SpanPolicy::kAllocatorCount] )
        {
            _table.release( pDevice );
            if ( _table.ensureCapacity( pDevice, static_cast<uint32>( sizeof( uint32 ) ), arrCapacity[0], kUsage, true, false, nullptr ) )
                return true;
            SW_LOG_ERROR_ID( "GPUVertexAnimationPool.CouldNotCreateVertex", "Could not create the vertex animation table (%# words) - meshes with vertex animation are not drawn", arrCapacity[0] );
            _listBuiltContentID.clear();
            return false;
        };
        const uint32 unplacedCount = _spans.repack( arrMinimum, arrMaximum, create, [&]( const IdentityToken&, const Entry& entry, bool bPlaced )
        {
            if ( bPlaced )
                uploadEntry( phase, *entry._payload._pAnimation, entry._arrBase[0] );
        } );
        // 상한 안에서 다 못 담는다 — 담은 것까지만 풀에 있고 나머지 메시는 그리지 않는다.
        if ( unplacedCount > 0 )
            SW_LOG_ERROR_ID( "GPUVertexAnimationPool.VertexAnimationPoolFull", "Vertex animation pool is full (%# words) - some meshes with vertex animation are not drawn", getWordCount() );
    }

    void GPUVertexAnimationPool::rebuild( const RHIUploadPhase& phase, const vector<Mesh*>& listMesh )
    {
        IRHIDevice* const pDevice = &phase.getDevice();
        // 테이블은 베이크하고 나면 변하지 않는다. 목록(메시마다 내용 토큰 — 주소가 아니다)이 같고 `Busy` 로 미룬 업로드가 없으면 아무것도 하지 않는다.
        const bool bUploadRetry = _uploadRetry.consumeRetry();
        bool       bSame        = _listBuiltContentID.size() == listMesh.size();
        for ( size_t index = 0; bSame && index < listMesh.size(); ++index )
        {
            bSame = listMesh[index] != nullptr && _listBuiltContentID[index] == listMesh[index]->getContentID();
        }
        if ( bSame && bUploadRetry == false )
            return;
        _listBuiltContentID.clear();
        for ( const Mesh* pMesh : listMesh )
        {
            _listBuiltContentID.push_back( pMesh != nullptr ? pMesh->getContentID() : IdentityToken{} );
        }

        // 반납한 구간은 이번 펜스 값을 GPU 가 끝낸 뒤에야 다시 내준다(앞 프레임이 아직 읽는 구간을 덮어쓰지 않는다).
        _spans.beginUpdate( *pDevice );
        for ( const Mesh* pMesh : listMesh )
        {
            const MeshVertexAnimation* pAnimation = ( pMesh != nullptr ) ? pMesh->findVertexAnimation() : nullptr;
            if ( pAnimation == nullptr || pAnimation->isEmpty() )
                continue;
            const size_t needed = shaderslot::kVertexAnimationHeaderWords + pAnimation->_listFrameVertex.size() * shaderslot::kVertexAnimationWordsPerElement;
            if ( needed > kMaxWordCount )
            {
                // 상한 초과는 오류다 — 이 메시는 풀에 없고(getBaseOf = kInvalidPoolBase) 그 배치는 그리지 않는다(바인드 포즈로 대신 그리지 않는다, GPUMeshBatchBinding::_bDeformRefused).
                SW_LOG_ERROR_ID( "GPUVertexAnimationPool.VertexAnimationPoolLimit", "Vertex animation pool limit exceeded (%# words, table needs %#) - that mesh is not drawn", kMaxWordCount, static_cast<uint32>( needed ) );
                continue;
            }
            const uint32 arrCount[SpanPolicy::kSpanCount] = { static_cast<uint32>( needed ) };
            Entry&       entry                            = _spans.mark( pAnimation->_contentID, arrCount );
            entry._payload._pAnimation                    = pAnimation;
        }
        const bool bChanged = _spans.sweep( []( const Entry& ) {} );
        if ( _spans.isEmpty() )
        {
            _table.release( pDevice );
            _spans.clear();
            return;
        }
        const bool bTableCurrent = bChanged == false && _table.isValid();
        if ( bTableCurrent && bUploadRetry == false )
            return;

        // 새로 들어온 테이블(예산 때문에 못 들어간 것의 다시 시도 포함)의 구간만 올린다. 자리가 모자라거나 미룬 업로드가 있으면 새 버퍼에 전부 다시 올린다
        // (어느 테이블을 못 올렸는지 따로 들지 않는다 — 모프 풀과 같은 규칙).
        const auto onPlaced = [this, &phase]( const IdentityToken&, const Entry& entry )
        { uploadEntry( phase, *entry._payload._pAnimation, entry._arrBase[0] ); };
        const bool bNeedsRepack = bUploadRetry || _table.isValid() == false;
        if ( bNeedsRepack || _spans.placeAdded( onPlaced ) == false )
            repack( phase );
    }

    uint32 GPUVertexAnimationPool::getBaseOf( const Mesh* pMesh ) const
    {
        const MeshVertexAnimation* pAnimation = ( pMesh != nullptr ) ? pMesh->findVertexAnimation() : nullptr;
        if ( pAnimation == nullptr )
            return kInvalidPoolBase;
        const Entry* const pEntry = _spans.find( pAnimation->_contentID );
        return ( pEntry != nullptr && pEntry->isPlaced() ) ? pEntry->_arrBase[0] : kInvalidPoolBase;
    }

    void GPUVertexAnimationPool::release( IRHIDevice* pDevice )
    {
        _table.release( pDevice );
        _spans.clear();
        _listBuiltContentID.clear();
        _uploadRetry.reset();
    }
} // namespace sw
