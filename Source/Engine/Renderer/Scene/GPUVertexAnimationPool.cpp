#include "pch.h"

#include "Engine/Renderer/Scene/GPUVertexAnimationPool.h"

#include "Core/Log/Logger.h"
#include "Core/Math/BitUtil.h"
#include "Core/Math/MathUtil.h"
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
            Memory::copy( listWord.data() + shaderslot::kVertexAnimationHeaderWords, animation._listFrameVertex.data(),
                          animation._listFrameVertex.size() * sizeof( MeshVertexAnimationElement ) );
        // shortcut: `Busy` 면 이 테이블은 다음 rebuild 까지 비어 있다. 정점 풀처럼 자리를 놓고 다시 내게 하려면 rebuild 의 재시도 표시가 필요하다.
        if ( _table.upload( phase, listWord.data(), static_cast<uint32>( listWord.size() * sizeof( uint32 ) ), base * static_cast<uint32>( sizeof( uint32 ) ) ) != RHISubmitResult::Accepted )
            SW_LOG_ERROR_ID( "GPUVertexAnimationPool.TableUploadFailed", "Could not upload a vertex animation table (%# words) - its meshes animate wrongly until the pool is rebuilt", static_cast<uint32>( listWord.size() ) );
    }

    bool GPUVertexAnimationPool::resetStorage( IRHIDevice* pDevice, uint32 capacity )
    {
        _mapEntry.clear();
        _mapRecord.clear();
        _mapBase.clear();
        constexpr RHIBufferUsage kUsage = RHIBufferUsage::Structured | RHIBufferUsage::ShaderResource;
        // 풀은 늘 새 버퍼로 다시 만든다(옛 버퍼는 장치가 프레임 지연으로 놓는다 — 정점 풀 · 모프 스킨 풀과 같은 규칙). 크기가 맞는다고 옛 버퍼를 그대로 쓰면 펜스를 기다리던
        // 반납 구간을 0 번부터 바로 덮는다 — 평소 길(`rebuild`)은 그 구간을 펜스가 지난 뒤에만 다시 쓴다. 못 만들면(장치 메모리 부족) 테이블 없이 번호만 나가지 않게
        // 모든 메시를 풀에서 빼고 오류를 남긴다 — 그 배치들은 그리지 않는다. 다음 프레임에 다시 시도한다.
        _table.release( pDevice );
        if ( _table.ensureCapacity( pDevice, static_cast<uint32>( sizeof( uint32 ) ), capacity, kUsage, true, false, nullptr ) == false )
        {
            SW_LOG_ERROR_ID( "GPUVertexAnimationPool.CouldNotCreateVertex", "Could not create the vertex animation table (%# words) - meshes with vertex animation are not drawn", capacity );
            _allocator.reset( 0 );
            _listBuiltContentID.clear();
            _wordCount = 0;
            return false;
        }
        _allocator.reset( capacity );
        _wordCount = capacity;
        return true;
    }

    bool GPUVertexAnimationPool::placeWanted( const RHIUploadPhase& phase, const vector<VertexAnimationMeshRequest>& listWanted, const vector<size_t>& listIndex )
    {
        for ( const size_t index : listIndex )
        {
            const VertexAnimationMeshRequest& wanted = listWanted[index];
            const auto                        shared = _mapEntry.find( wanted._pAnimation );
            if ( shared != _mapEntry.end() )
            {
                ++shared->second._refCount;
                _mapRecord[wanted._contentID] = MeshRecord{ wanted._pAnimation };
                continue;
            }
            const size_t needed = shaderslot::kVertexAnimationHeaderWords + wanted._pAnimation->_listFrameVertex.size() * shaderslot::kVertexAnimationWordsPerElement;
            if ( needed > kMaxWordCount )
            {
                // 상한 초과는 오류다 — 이 메시는 풀에 없고(getBaseOf = kInvalidBase) 그 배치는 그리지 않는다(바인드 포즈로 대신 그리지 않는다, GPUMeshBatchBinding::_bDeformRefused).
                SW_LOG_ERROR_ID( "GPUVertexAnimationPool.VertexAnimationPoolLimit", "Vertex animation pool limit exceeded (%# words, table needs %#) - that mesh is not drawn", kMaxWordCount, static_cast<uint32>( needed ) );
                continue;
            }
            const uint32 base = _allocator.allocate( static_cast<uint32>( needed ) );
            if ( base == SpanAllocator::kInvalidOffset )
                return false;
            _mapEntry.emplace( wanted._pAnimation, Entry{ base, static_cast<uint32>( needed ), 1u } );
            _mapRecord[wanted._contentID] = MeshRecord{ wanted._pAnimation };
            uploadEntry( phase, *wanted._pAnimation, base );
        }
        return true;
    }

    void GPUVertexAnimationPool::refreshBases()
    {
        _mapBase.clear();
        for ( const auto& record : _mapRecord )
        {
            const auto entry = _mapEntry.find( record.second._pAnimation );
            if ( entry != _mapEntry.end() )
                _mapBase.emplace( record.first, entry->second._base );
        }
    }

    void GPUVertexAnimationPool::rebuild( const RHIUploadPhase& phase, const vector<Mesh*>& listMesh )
    {
        IRHIDevice* const pDevice = &phase.getDevice();
        // 테이블은 베이크하고 나면 변하지 않는다. 목록(메시마다 내용 토큰 — 주소가 아니다)이 같으면 아무것도 하지 않는다.
        bool bSame = _listBuiltContentID.size() == listMesh.size();
        for ( size_t index = 0; bSame && index < listMesh.size(); ++index )
        {
            bSame = listMesh[index] != nullptr && _listBuiltContentID[index] == listMesh[index]->getContentID();
        }
        if ( bSame )
            return;

        _listBuiltContentID.clear();
        vector<VertexAnimationMeshRequest> listWanted;
        for ( const Mesh* pMesh : listMesh )
        {
            const IdentityToken contentID = pMesh != nullptr ? pMesh->getContentID() : IdentityToken{};
            _listBuiltContentID.push_back( contentID );
            const MeshVertexAnimation* pAnimation = ( pMesh != nullptr ) ? pMesh->findVertexAnimation() : nullptr;
            if ( pAnimation == nullptr || pAnimation->isEmpty() )
                continue;
            listWanted.push_back( VertexAnimationMeshRequest{ pAnimation, contentID } );
        }

        // 반납한 구간은 그 재구성이 낸 펜스 값을 GPU 가 끝낸 뒤에야 다시 내준다(앞 프레임이 아직 읽는 구간을 덮어쓰지 않는다).
        const uint64 retireFenceValue = _gpuFence.signal( *pDevice );
        _allocator.retireDeferred( _gpuFence.getCompletedValue() );

        // 1) 내용이 그대로인 메시의 기록은 남기고, 아무 메시도 쓰지 않게 된 테이블의 구간은 돌려받는다.
        unordered_map<IdentityToken, MeshRecord>          mapKeptRecord;
        unordered_map<const MeshVertexAnimation*, uint32> mapKeptRef;
        vector<size_t>                                    listPending;
        for ( size_t index = 0; index < listWanted.size(); ++index )
        {
            const VertexAnimationMeshRequest& wanted = listWanted[index];
            const auto                        record = _mapRecord.find( wanted._contentID );
            const bool                        bKept  = record != _mapRecord.end() && record->second._pAnimation == wanted._pAnimation && _mapEntry.find( wanted._pAnimation ) != _mapEntry.end();
            if ( bKept )
            {
                mapKeptRecord.emplace( wanted._contentID, record->second );
                ++mapKeptRef[wanted._pAnimation];
            }
            else
            {
                listPending.push_back( index );
            }
        }
        vector<const MeshVertexAnimation*> listDropped;
        for ( auto& entry : _mapEntry )
        {
            const auto kept = mapKeptRef.find( entry.first );
            if ( kept == mapKeptRef.end() )
            {
                _allocator.freeDeferred( entry.second._base, entry.second._wordCount, retireFenceValue );
                listDropped.push_back( entry.first );
            }
            else
            {
                entry.second._refCount = kept->second;
            }
        }
        for ( const MeshVertexAnimation* pDropped : listDropped )
        {
            _mapEntry.erase( pDropped );
        }
        _mapRecord = std::move( mapKeptRecord );

        // 2) 새로 들어온 메시를 둔다. 구간이 모자라면 용량을 넉넉히 잡아 전부 다시 올린다(버퍼는 자라면 새로 만들어져 옛 내용이 따라오지 않는다).
        if ( placeWanted( phase, listWanted, listPending ) == false )
        {
            size_t totalWords = 0;
            for ( const VertexAnimationMeshRequest& wanted : listWanted )
            {
                totalWords += shaderslot::kVertexAnimationHeaderWords + wanted._pAnimation->_listFrameVertex.size() * shaderslot::kVertexAnimationWordsPerElement;
            }
            // 같은 테이블을 나누는 메시를 두 번 센 만큼 넉넉하다. 반을 더 얹어 다음 재구성이 구간 갱신으로 끝나게 한다.
            const size_t   wantedWords = totalWords + totalWords / 2u + 1024u;
            const uint32   capacity    = static_cast<uint32>( MathUtil::min( wantedWords, static_cast<size_t>( kMaxWordCount ) ) );
            vector<size_t> listAll( listWanted.size() );
            for ( size_t index = 0; index < listAll.size(); ++index )
            {
                listAll[index] = index;
            }
            if ( resetStorage( pDevice, capacity ) == false )
                return;
            if ( placeWanted( phase, listWanted, listAll ) == false )
            {
                // 상한 안에서 다 못 담는다 — 담은 것까지만 풀에 있고 나머지 메시는 그리지 않는다.
                SW_LOG_ERROR_ID( "GPUVertexAnimationPool.VertexAnimationPoolFull", "Vertex animation pool is full (%# words) - some meshes with vertex animation are not drawn", capacity );
            }
        }
        refreshBases();
    }

    uint32 GPUVertexAnimationPool::getBaseOf( const Mesh* pMesh ) const
    {
        if ( pMesh == nullptr )
            return kInvalidBase;
        const auto it = _mapBase.find( pMesh->getContentID() );
        return ( it != _mapBase.end() ) ? it->second : kInvalidBase;
    }

    void GPUVertexAnimationPool::release( IRHIDevice* pDevice )
    {
        _table.release( pDevice );
        _allocator.reset( 0 );
        _mapEntry.clear();
        _mapRecord.clear();
        _mapBase.clear();
        _listBuiltContentID.clear();
        _wordCount = 0;
    }
} // namespace sw
