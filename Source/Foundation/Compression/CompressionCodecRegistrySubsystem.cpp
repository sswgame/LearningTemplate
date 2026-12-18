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

        /** @brief 내장 코덱입니다. 프로세스 수명의 정적 객체라 레지스트리 · `findCodec` 이 소유하지 않는 포인터로 내준다(별칭 생성자). */
        NullCompressionCodec s_nullCodec;
        RLECompressionCodec  s_rleCodec;

        /** @brief @p type 이 내장 코덱이면 그 코덱, 아니면 nullptr 입니다. */
        shared_ptr<ICompressionCodec> findBuiltinCodec( CompressionCodecKind type )
        {
            if ( type == CompressionCodecKind::None )
                return shared_ptr<ICompressionCodec>( shared_ptr<void>{}, &s_nullCodec );
            if ( type == CompressionCodecKind::RLE )
                return shared_ptr<ICompressionCodec>( shared_ptr<void>{}, &s_rleCodec );
            return nullptr;
        }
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

    shared_ptr<ICompressionCodec> CompressionCodecRegistrySubsystem::findCodec( CompressionCodecKind type, const CompressionCodecRegistrySubsystem* pRegistry )
    {
        if ( pRegistry == nullptr )
            pRegistry = getActive();
        if ( pRegistry != nullptr )
        {
            shared_ptr<ICompressionCodec> pCodec = pRegistry->getCodec( type );
            if ( pCodec != nullptr )
                return pCodec;
        }
        return findBuiltinCodec( type );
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
        // 구독 번호도 함께 사라진다 — 다시 선 뒤(`initialize` 의 내장 코덱) 옛 구독이 풀려도 같은 종류의 새 등록을 거두지 않는다.
        _mapCodec.clear();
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
            id              = _ownerIDAllocator.allocate();
            _mapCodec[type] = CodecEntry{ shared_ptr<ICompressionCodec>( std::move( codec ) ), id }; // 교체 — 옛 구독은 이제 아무것도 거두지 않는다
        }
        return _subscriptions.issue( id );
    }

    void CompressionCodecRegistrySubsystem::releaseSubscription( uint64 id )
    {
        ScopedLock<mutex> lock{ _mutex };
        for ( auto it = _mapCodec.begin(); it != _mapCodec.end(); ++it )
        {
            if ( it->second._ownerID != id )
                continue;
            _mapCodec.erase( it );
            return;
        }
    }

    shared_ptr<ICompressionCodec> CompressionCodecRegistrySubsystem::getCodec( CompressionCodecKind type ) const
    {
        ScopedLock<mutex> lock{ _mutex };
        const auto        iter = _mapCodec.find( type );
        if ( iter != _mapCodec.end() )
            return iter->second._pCodec;

        return nullptr;
    }

    shared_ptr<ICompressionCodec> CompressionCodecRegistrySubsystem::getCodec( string_view name ) const
    {
        ScopedLock<mutex> lock{ _mutex };
        for ( const auto& [key, entry] : _mapCodec )
        {
            if ( entry._pCodec != nullptr && name == entry._pCodec->getCodecName() )
                return entry._pCodec;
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
        _mapCodec[CompressionCodecKind::None] = CodecEntry{ findBuiltinCodec( CompressionCodecKind::None ), 0 };
        _mapCodec[CompressionCodecKind::RLE]  = CodecEntry{ findBuiltinCodec( CompressionCodecKind::RLE ), 0 };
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
