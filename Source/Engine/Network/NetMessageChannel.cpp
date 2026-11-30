#include "pch.h"

#include "Engine/Network/NetMessageChannel.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Hash/Hash.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringBuilder.h"

#include <algorithm>

namespace sw
{
    namespace
    {
        /** @brief 접은 값이 0 이 나왔을 때 대신 쓰는 값입니다 — 0 은 "등록 없음" 의 뜻으로 남겨 둔다. */
        constexpr uint64 kNonEmptySchemaHash = 1;

    } // namespace
} // namespace sw

namespace sw
{
    NetMessageChannel::NetMessageChannel()
        : _listEntry{}
        , _bSealed{ SW_FALSE }
    {
    }

    bool NetMessageChannel::addEntry( const EntryRole role, uint8 kind, uint64 schemaHash )
    {
        if ( _bSealed == SW_TRUE )
        {
            SW_LOG_ERROR_ID( "NetMessageChannel.MessageKindXRegistered", "message kind 0x%02x is registered after the channel was sealed - the handshake version would not cover it", kind );
            return false;
        }
        for ( const Entry& entry : _listEntry )
        {
            if ( entry._kind == kind && entry._role == role )
            {
                // 두 처리기가 한 번호를 쥐면 양 끝이 같은 바이트를 다른 형식으로 읽는다. 언리얼의 겹친 네트 메시지 번호처럼 멈춘다.
                StringBuilder<constant::buffer::kMax32> kindText;
                kindText.appendFormat( "0x%02x", kind );
                reportRegistrationRejected( RegistrationResult::DuplicateName, role == EntryRole::Message ? "Net message kind" : "Net replicated type", kindText.view(), nullptr,
                                            DuplicateNamePolicy::Fatal );
                return false;
            }
        }
        _listEntry.push_back( Entry{ schemaHash, kind, role } );
        return true;
    }

    uint64 NetMessageChannel::computeSchemaHash() const
    {
        if ( _listEntry.empty() )
            return 0;
        // 등록 순서가 아니라 (역할, 번호) 순이다 — 두 빌드가 같은 것을 다른 순서로 등록해도 같은 값이다.
        vector<Entry> listSorted = _listEntry;
        VectorUtil::sort( listSorted, []( const Entry& left, const Entry& right )
        { return left._role != right._role ? left._role < right._role : left._kind < right._kind; } );
        uint64 hash = Hash::kSeed64;
        for ( const Entry& entry : listSorted )
        {
            const uint8 arrHead[] = { static_cast<uint8>( entry._role ), entry._kind };
            hash                  = Hash::compute( arrHead, sizeof( arrHead ), hash );
            // 모든 대상 플랫폼(x64 · ARM64 · wasm)이 리틀 엔디언이라 바이트 그대로 접는다.
            hash = Hash::compute( &entry._schemaHash, sizeof( entry._schemaHash ), hash );
        }
        return hash != 0 ? hash : kNonEmptySchemaHash; // 0 은 "등록 없음" 이다
    }

    bool NetMessageChannel::seal( const NetEndpointConfig& baseSettings, NetEndpointConfig& outSettings )
    {
        if ( _bSealed == SW_TRUE || _listEntry.empty() )
        {
            SW_LOG_ERROR_ID( "NetMessageChannel.ChannelCannotSealedSeal", "the channel cannot be sealed (%#) - seal once, after registering at least one message", _bSealed == SW_TRUE ? "already sealed" : "nothing registered" );
            return false;
        }
        // 등록 순서가 아니라 종류 순이다 — 두 빌드가 같은 메시지를 다른 순서로 등록해도 같은 버전이 된다.
        VectorUtil::sort( _listEntry, []( const Entry& left, const Entry& right )
        { return left._role != right._role ? left._role < right._role : left._kind < right._kind; } );
        uint32 version = Hash::compute<HashAlgorithm::FNV1a32>( static_cast<uint32>( baseSettings._wireVersion ) );
        for ( const Entry& entry : _listEntry )
        {
            // 복제 타입만 역할을 더 섞는다 — 메시지만 든 채널의 버전은 예전과 같다.
            if ( entry._role == EntryRole::Replicated )
                version = Hash::compute<HashAlgorithm::FNV1a32>( static_cast<uint32>( entry._role ), version );
            version = Hash::compute<HashAlgorithm::FNV1a32>( static_cast<uint32>( entry._kind ), version );
            version = Hash::compute<HashAlgorithm::FNV1a32>( static_cast<uint32>( entry._schemaHash ), version );
            version = Hash::compute<HashAlgorithm::FNV1a32>( static_cast<uint32>( entry._schemaHash >> 32 ), version );
        }
        outSettings              = baseSettings;
        outSettings._wireVersion = version;
        _bSealed                 = SW_TRUE;
        return true;
    }

    bool NetMessageChannel::isRegisteredForUse( const EntryRole role, uint8 kind, uint64 schemaHash ) const
    {
        if ( _bSealed == SW_FALSE )
        {
            SW_LOG_ERROR_ID( "NetMessageChannel.MessageKindXUsed", "message kind 0x%02x is used before the channel was sealed - the peer has not confirmed the schema", kind );
            return false;
        }
        for ( const Entry& entry : _listEntry )
        {
            if ( entry._role == role && entry._kind == kind && entry._schemaHash == schemaHash )
                return true;
        }
        SW_LOG_ERROR_ID( "NetMessageChannel.MessageKindXNot", "message kind 0x%02x is not registered with this type on the channel", kind );
        return false;
    }

    void NetMessageChannel::logMissingSchema( const hashed_string& typeFqn, const Error& reason )
    {
        SW_LOG_ERROR_ID( "NetMessageChannel.NoLayoutSchema", "%# has no layout schema (%#: %#) - it cannot be registered on a net channel", typeFqn.c_str(), reason.message(), reason.detail() );
    }
} // namespace sw
