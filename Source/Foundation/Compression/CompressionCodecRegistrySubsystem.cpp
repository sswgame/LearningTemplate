/**
 * @file CompressionCodecRegistrySubsystem.cpp
 * @brief 압축 코덱 레지스트리 구현입니다.
 */
#include "pch.h"

#include "Foundation/Compression/CompressionCodecRegistrySubsystem.h"

#include "Core/Base/atomic.h"
#include "Core/Log/Logger.h"

namespace sw
{
    namespace
    {
        /**
         * @brief 활성 레지스트리를 거는 대상입니다. 인스턴스가 아니라 포인터이며, 소유자는 Engine 또는 테스트 호스트입니다.
         * @details 렌더 스레드와 잡 스레드가 압축 경로를 동시에 지나가므로 원자적으로 읽고 씁니다.
         */
        Subscription::Target<CompressionCodecRegistrySubsystem, Subscription::Capacity::Single> s_activeRegistryTarget{};
    } // namespace

    Subscription CompressionCodecRegistrySubsystem::bindActive( CompressionCodecRegistrySubsystem* pRegistry )
    {
        return s_activeRegistryTarget.bind( pRegistry );
    }

    Subscription::Target<CompressionCodecRegistrySubsystem, Subscription::Capacity::Single>& CompressionCodecRegistrySubsystem::getActiveTarget()
    {
        return s_activeRegistryTarget;
    }

    shared_ptr<ICompressionCodec> CompressionCodecRegistrySubsystem::findCodec( CompressionCodecType type, const CompressionCodecRegistrySubsystem* pRegistry )
    {
        if ( pRegistry == nullptr )
            pRegistry = s_activeRegistryTarget.get();
        if ( pRegistry == nullptr )
        {
            SW_LOG_ERROR_ID( "Compression.NoRegistry", "No codec registry is bound - codec %# cannot be looked up", static_cast<uint32>( type ) );
            return nullptr;
        }
        {
            scoped_lock<mutex> lock{ pRegistry->_mutex };
            const auto         iter = pRegistry->_mapCodec.find( type );
            if ( iter != pRegistry->_mapCodec.end() )
                return iter->second._pCodec;
        }
        for ( const shared_ptr<ICompressionCodec>& pCodec : pRegistry->_listEngineCodec )
        {
            if ( pCodec->getCodecType() == type )
                return pCodec;
        }
        return nullptr;
    }

    CompressionCodecRegistrySubsystem::CompressionCodecRegistrySubsystem()
        : _listEngineCodec{ CompressionCodecTypeInfo::makeCodecs() }
        , _mutex{}
        , _mapCodec{}
    {
    }

    CompressionCodecRegistrySubsystem::~CompressionCodecRegistrySubsystem()
    {
        // 슬롯 등록을 먼저 걷는다 — 소유자가 사라진 뒤의 압축 경로(`CompressionStream`)는 해제된 레지스트리를 읽지 않고 실패한다. 다른 쪽이 건 토큰은 그쪽이 먼저 놓는다.
        _activeSubscription.reset();
        SW_ASSERT( s_activeRegistryTarget.get() != this && "CompressionCodecRegistrySubsystem destroyed while still bound as the active registry - release the bindActive token first" );
    }

    Subscription CompressionCodecRegistrySubsystem::registerCodec( unique_ptr<ICompressionCodec> codec )
    {
        if ( codec == nullptr )
            return {};

        const CompressionCodecType type = codec->getCodecType();
        SW_LOG_INFO_ID( "Compression.RegisteredCodecType", "Registered codec: %# (type=%#)", codec->getCodecName(), static_cast<uint32>( type ) );

        uint64 id{ 0 };
        {
            scoped_lock<mutex> lock{ _mutex };
            id              = _ownerIDAllocator.allocate();
            _mapCodec[type] = CodecEntry{ shared_ptr<ICompressionCodec>( std::move( codec ) ), id }; // 교체 — 옛 구독은 이제 아무것도 거두지 않는다
        }
        return _subscriptionTarget.makeSubscription( id );
    }

    void CompressionCodecRegistrySubsystem::releaseSubscription( uint64 id )
    {
        scoped_lock<mutex> lock{ _mutex };
        for ( auto it = _mapCodec.begin(); it != _mapCodec.end(); ++it )
        {
            if ( it->second._ownerID != id )
                continue;
            _mapCodec.erase( it );
            return;
        }
    }

    SubsystemInitResult CompressionCodecRegistrySubsystem::initializeSubsystem()
    {
        _activeSubscription = bindActive( this );
        return SubsystemInitResult::Succeeded;
    }
} // namespace sw
