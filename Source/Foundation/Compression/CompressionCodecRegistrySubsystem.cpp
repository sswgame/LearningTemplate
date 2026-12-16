/**
 * @file CompressionCodecRegistrySubsystem.cpp
 * @brief 압축 코덱 레지스트리 구현입니다.
 */
#include "pch.h"

#include "Foundation/Compression/CompressionCodecRegistrySubsystem.h"

#include "Core/Concurrency/atomic.h"
#include "Core/Log/Logger.h"

#include "Foundation/Compression/RLECompressionCodec.h"

namespace sw
{
    namespace
    {
        /**
         * @brief 활성 레지스트리 슬롯입니다. 인스턴스가 아니라 포인터이며, 소유자는 Engine 또는 테스트 호스트입니다.
         * @details 렌더 스레드와 잡 스레드가 압축 경로를 동시에 지나가므로 원자적으로 읽고 씁니다.
         */
        ObserverSlot<CompressionCodecRegistrySubsystem> s_activeRegistrySlot{};
    } // namespace

    CompressionCodecRegistrySubsystem::ActiveSubscription CompressionCodecRegistrySubsystem::bindActive( CompressionCodecRegistrySubsystem* pRegistry )
    {
        return s_activeRegistrySlot.bind( pRegistry );
    }

    CompressionCodecRegistrySubsystem::ActiveSuspension CompressionCodecRegistrySubsystem::suspendActive()
    {
        return ActiveSuspension{ s_activeRegistrySlot };
    }

    CompressionCodecRegistrySubsystem* CompressionCodecRegistrySubsystem::getActive()
    {
        return s_activeRegistrySlot.get();
    }

    CompressionCodecRegistrySubsystem::CompressionCodecRegistrySubsystem()
        : _mutex{}
        , _mapCodec{}
    {
        registerBuiltinCodecs();
    }

    CompressionCodecRegistrySubsystem::~CompressionCodecRegistrySubsystem()
    {
        // 슬롯 등록을 먼저 걷는다 — 소유자가 사라진 뒤의 압축 경로(`CompressionStream`)가 해제된 레지스트리를 읽지 않고 내장 코덱으로 간다. 다른 쪽이 건 토큰은 그쪽이 먼저 놓는다.
        _activeSubscription.reset();
        SW_ASSERT( s_activeRegistrySlot.get() != this && "CompressionCodecRegistrySubsystem destroyed while still bound as the active registry - release the bindActive token first" );
    }

    void CompressionCodecRegistrySubsystem::initialize()
    {
        ScopedLock<mutex> lock{ _mutex };
        if ( _mapCodec.empty() )
            registerBuiltinCodecs();
    }

    void CompressionCodecRegistrySubsystem::shutdown()
    {
        ScopedLock<mutex> lock{ _mutex };
        _mapCodec.clear();
        // 등록 구독의 주인 표도 비운다. 남기면 다시 선 뒤(`initialize` 의 내장 코덱) 옛 구독이 풀릴 때 같은 종류의 새 등록을 거둔다.
        _mapOwner.clear();
    }

    Subscription CompressionCodecRegistrySubsystem::registerCodec( unique_ptr<ICompressionCodec> codec )
    {
        if ( codec == nullptr )
            return {};

        const CompressionCodecKind type = codec->getCodecType();
        SW_LOG_INFO_ID( "Compression.RegisteredCodecType", "Registered codec: %# (type=%#)", codec->getCodecName(), static_cast<uint32>( type ) );

        uint64 id{ 0 };
        {
            ScopedLock<mutex> lock{ _mutex };
            _mapCodec[type] = std::move( codec );
            id              = _ownerIDAllocator.allocate();
            _mapOwner[type] = id; // 교체 — 옛 구독은 이제 아무것도 거두지 않는다
        }
        return _subscriptions.issue( id );
    }

    void CompressionCodecRegistrySubsystem::releaseSubscription( uint64 id )
    {
        ScopedLock<mutex> lock{ _mutex };
        for ( auto it = _mapOwner.begin(); it != _mapOwner.end(); ++it )
        {
            if ( it->second != id )
                continue;
            _mapCodec.erase( it->first );
            _mapOwner.erase( it );
            return;
        }
    }

    shared_ptr<ICompressionCodec> CompressionCodecRegistrySubsystem::getCodec( CompressionCodecKind type ) const
    {
        ScopedLock<mutex> lock{ _mutex };
        const auto        iter = _mapCodec.find( type );
        if ( iter != _mapCodec.end() )
            return iter->second;

        return nullptr;
    }

    shared_ptr<ICompressionCodec> CompressionCodecRegistrySubsystem::getCodec( string_view name ) const
    {
        ScopedLock<mutex> lock{ _mutex };
        for ( const auto& [key, codec] : _mapCodec )
        {
            if ( codec != nullptr && name == codec->getCodecName() )
                return codec;
        }
        return nullptr;
    }

    bool CompressionCodecRegistrySubsystem::isCodecRegistered( CompressionCodecKind type ) const
    {
        ScopedLock<mutex> lock{ _mutex };
        return _mapCodec.find( type ) != _mapCodec.end();
    }

    void CompressionCodecRegistrySubsystem::registerBuiltinCodecs()
    {
        _mapCodec[CompressionCodecKind::None] = sw::make_shared<NullCompressionCodec>();
        _mapCodec[CompressionCodecKind::RLE]  = sw::make_shared<RLECompressionCodec>();
    }

} // namespace sw

namespace sw
{
    SubsystemInitResult CompressionCodecRegistrySubsystem::initializeSubsystem()
    {
        initialize();
        _activeSubscription = bindActive( this );
        return SubsystemInitResult::Succeeded;
    }
} // namespace sw
