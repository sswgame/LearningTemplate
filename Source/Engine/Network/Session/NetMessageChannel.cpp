#include "pch.h"

#include "Engine/Network/Session/NetMessageChannel.h"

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

    NetMessageChannel::NetMessageChannel()
        : _entryList{}
        , _bSealed{ SW_FALSE }
    {
    }

    bool NetMessageChannel::addEntry( const EntryRole role, uint8 type, uint64 schemaHash )
    {
        if ( _bSealed == SW_TRUE )
        {
            SW_LOG_ERROR_ID( "NetMessageChannel.MessageTypeXRegistered", "message kind 0x%02x is registered after the channel was sealed - the handshake version would not cover it", type );
            return false;
        }
        for ( const Entry& entry : _entryList )
        {
            if ( entry._type == type && entry._role == role )
            {
                // 두 처리기가 한 번호를 쥐면 양 끝이 같은 바이트를 다른 형식으로 읽는다. 언리얼의 겹친 네트 메시지 번호처럼 멈춘다.
                StringBuilder<constant::buffer::kMax32> typeText;
                typeText.appendFormat( "0x%02x", type );
                RegistrationUtil::reportRejected( RegistrationResult::DuplicateName, role == EntryRole::Message ? "Net message kind" : "Net replicated type", typeText.view(), nullptr,
                                                  DuplicateNamePolicy::Fatal );
                return false;
            }
        }
        _entryList.push_back( Entry{ schemaHash, type, role } );
        return true;
    }

    uint64 NetMessageChannel::computeSchemaHash() const
    {
        if ( _entryList.empty() )
            return 0;
        // 등록 순서가 아니라 (역할, 번호) 순이다 — 두 빌드가 같은 것을 다른 순서로 등록해도 같은 값이다.
        vector<Entry> sortedList = _entryList;
        VectorUtil::sort( sortedList, Entry::isBefore );
        Hasher hasher;
        for ( const Entry& entry : sortedList )
        {
            hasher.add( static_cast<uint8>( entry._role ) ).add( entry._type ).add( entry._schemaHash );
        }
        const uint64 hash = hasher.finish();
        return hash != 0 ? hash : kNonEmptySchemaHash; // 0 은 "등록 없음" 이다
    }

    bool NetMessageChannel::seal( const NetEndpointDesc& baseSettings, NetEndpointDesc& outSettings )
    {
        if ( _bSealed == SW_TRUE || _entryList.empty() )
        {
            SW_LOG_ERROR_ID( "NetMessageChannel.ChannelCannotSealedSeal", "the channel cannot be sealed (%#) - seal once, after registering at least one message", _bSealed == SW_TRUE ? "already sealed" : "nothing registered" );
            return false;
        }
        // 등록 순서가 아니라 종류 순이다 — 두 빌드가 같은 메시지를 다른 순서로 등록해도 같은 버전이 된다.
        VectorUtil::sort( _entryList, Entry::isBefore );
        Hasher hasher;
        hasher.add( static_cast<uint32>( baseSettings._wireVersion ) );
        for ( const Entry& entry : _entryList )
        {
            // 복제 타입만 역할을 더 섞는다 — 메시지만 든 채널의 버전은 예전과 같다.
            if ( entry._role == EntryRole::Replicated )
                hasher.add( static_cast<uint32>( entry._role ) );
            hasher.add( static_cast<uint32>( entry._type ) ).add( entry._schemaHash );
        }
        outSettings              = baseSettings;
        outSettings._wireVersion = static_cast<uint32>( hasher.finish() );
        _bSealed                 = SW_TRUE;
        return true;
    }

    bool NetMessageChannel::isRegisteredForUse( const EntryRole role, uint8 type, uint64 schemaHash ) const
    {
        if ( _bSealed == SW_FALSE )
        {
            SW_LOG_ERROR_ID( "NetMessageChannel.MessageTypeXUsed", "message kind 0x%02x is used before the channel was sealed - the peer has not confirmed the schema", type );
            return false;
        }
        for ( const Entry& entry : _entryList )
        {
            const bool bSameEntry = entry._role == role && entry._type == type && entry._schemaHash == schemaHash;
            if ( bSameEntry )
                return true;
        }
        SW_LOG_ERROR_ID( "NetMessageChannel.MessageTypeXNot", "message kind 0x%02x is not registered with this type on the channel", type );
        return false;
    }

    optional<NetMessageTypeID> NetMessageChannel::readType( const NetMessageTypeSet& types, BitReader& inoutReader )
    {
        const uint32 wireType = inoutReader.readBits( 8 );
        if ( inoutReader.hasFailed() )
        {
            SW_LOG_ERROR_ID( "NetMessageChannel.MessageTypeTruncated", "a received message has no kind byte - the message is dropped" );
            return nullopt;
        }
        const optional<NetMessageTypeID> type = types.tryFromWire( wireType );
        if ( type.has_value() == false )
            SW_LOG_ERROR_ID( "NetMessageChannel.UnknownMessageType", "message kind 0x%02x is not one this receiver accepts - the message is dropped", wireType );
        return type;
    }

    void NetMessageChannel::logMissingSchema( const hashed_string& typeFullyQualifiedName, const Error& reason )
    {
        SW_LOG_ERROR_ID( "NetMessageChannel.NoLayoutSchema", "%# has no layout schema (%#) - it cannot be registered on a net channel", typeFullyQualifiedName.c_str(), reason );
    }
} // namespace sw
