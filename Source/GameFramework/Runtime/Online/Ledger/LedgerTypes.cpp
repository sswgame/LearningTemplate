#include "pch.h"

#include "GameFramework/Runtime/Online/Ledger/LedgerTypes.h"

#include "Core/Encoding/HexUtil.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/StringUtil.h"

#include "Engine/Reflection/ReflectionValidation.h"

#include "GameFramework/Runtime/Online/Store/ServiceKeyUtil.h"

namespace sw
{
    namespace
    {
        struct LedgerTypesInternal
        {
            static constexpr int32 kMaxEscrowDomainSize = 16;
            static constexpr int32 kMaxEscrowTokenSize  = 64;
        };
    } // namespace
} // namespace sw

namespace sw
{
    LedgerHolder LedgerHolder::makeAccount( uint64 accountID )
    {
        LedgerHolder holder;
        holder._kind      = LedgerHolderKind::Account;
        holder._accountID = accountID;
        return holder;
    }

    LedgerHolder LedgerHolder::makeEscrow( string_view domain, string_view token )
    {
        LedgerHolder holder;
        holder._kind         = LedgerHolderKind::Escrow;
        holder._escrowDomain = string( domain );
        holder._escrowToken  = string( token );
        return holder;
    }

    LedgerHolder LedgerHolder::makeMint()
    {
        LedgerHolder holder;
        holder._kind = LedgerHolderKind::Mint;
        return holder;
    }

    LedgerHolder LedgerHolder::makeSink()
    {
        LedgerHolder holder;
        holder._kind = LedgerHolderKind::Sink;
        return holder;
    }

    bool LedgerHolder::isValid() const
    {
        switch ( _kind )
        {
            case LedgerHolderKind::Account:
                return _accountID != 0;
            case LedgerHolderKind::Escrow:
                return isValidEscrowDomain( _escrowDomain ) && isValidEscrowToken( _escrowToken );
            case LedgerHolderKind::Mint:
            case LedgerHolderKind::Sink:
                return true;
            case LedgerHolderKind::Count:
                return false;
        }
        return false;
    }

    string LedgerHolder::makeKey() const
    {
        string key;
        switch ( _kind )
        {
            case LedgerHolderKind::Account:
            {
                key = "acct/";
                ServiceKeyUtil::appendHex64( key, _accountID );
                break;
            }
            case LedgerHolderKind::Escrow:
            {
                StringBuilder<constant::buffer::kMax128> escrowKey;
                escrowKey.appendFormat( "esc/%#/%#", _escrowDomain, _escrowToken );
                key = string( escrowKey.view() );
                break;
            }
            case LedgerHolderKind::Mint:
            {
                key = "sys/mint";
                break;
            }
            case LedgerHolderKind::Sink:
            {
                key = "sys/sink";
                break;
            }
            case LedgerHolderKind::Count:
            {
                break;
            }
        }
        return key;
    }

    bool LedgerHolder::operator==( const LedgerHolder& other ) const
    {
        if ( _kind != other._kind )
            return false;
        switch ( _kind )
        {
            case LedgerHolderKind::Account:
                return _accountID == other._accountID;
            case LedgerHolderKind::Escrow:
                return _escrowDomain == other._escrowDomain && _escrowToken == other._escrowToken;
            case LedgerHolderKind::Mint:
            case LedgerHolderKind::Sink:
            case LedgerHolderKind::Count:
                return true;
        }
        return true;
    }

    string LedgerJournalKey::makeFromIdempotency( string_view scope, uint64 keyHigh, uint64 keyLow )
    {
        string key{ scope };
        key.push_back( '/' );
        ServiceKeyUtil::appendHex64( key, keyHigh );
        ServiceKeyUtil::appendHex64( key, keyLow );
        return key;
    }

    bool LedgerJournalKey::makeFromToken( string_view scope, string_view token, string& outKey )
    {
        outKey.clear();
        // 상한 범위 + '/' + 상한 토큰의 16 진이 분개 키 상한 안이다(토큰 상한이 그 식에서 나온다) — 받은 범위 · 토큰은 언제나 원장이 받는 키가 된다.
        static_assert( LedgerConstant::kMaxJournalScopeSize + 1 + LedgerConstant::kMaxTokenBytes * 2 <= LedgerConstant::kMaxJournalKeySize );
        const bool bScopeOk = isValidScope( scope );
        const bool bTokenOk = token.empty() == false && token.size() <= static_cast<size_t>( LedgerConstant::kMaxTokenBytes );
        if ( bScopeOk == false || bTokenOk == false )
            return false;
        outKey.reserve( scope.size() + 1 + token.size() * 2 );
        outKey += scope;
        outKey.push_back( '/' );
        HexUtil::appendBytes( outKey, reinterpret_cast<const uint8*>( token.data() ), token.size() );
        return true;
    }

    string LedgerJournalKey::makeAccountScope( uint64 accountID )
    {
        string scope{ "acct." };
        ServiceKeyUtil::appendHex64( scope, accountID );
        return scope;
    }

    string LedgerJournalKey::makeAdminScope( uint64 adminAccountID )
    {
        string scope{ "gm." };
        ServiceKeyUtil::appendHex64( scope, adminAccountID );
        return scope;
    }

    optional<LedgerAssetID> LedgerAssetID::tryParse( string_view text )
    {
        if ( isValid( text ) == false )
            return nullopt;
        LedgerAssetID assetID;
        assetID._text = string( text );
        return assetID;
    }

    LedgerAssetID LedgerAssetID::parseOrEmpty( string_view text )
    {
        return tryParse( text ).value_or( LedgerAssetID{} );
    }

    bool LedgerAssetID::isValid( string_view text )
    {
        return StringUtil::isTokenText( text, LedgerConstant::kMaxAssetIDSize, "_.-" );
    }

    void LedgerAssetID::validateRead( ValidationContext& context ) const
    {
        if ( _text.empty() == false && isValid( _text ) == false )
            context.addError( "asset id is outside the ledger text rule [0-9a-z_.-]" );
    }

    LedgerTransferRequest::LedgerTransferRequest( const ILedgerPolicy& policy )
        : LedgerTransferRequest{ &policy }
    {
    }

    LedgerTransferRequest::LedgerTransferRequest( const ILedgerPolicy* pPolicy )
        : _listPosting{}
        , _journalKey{}
        , _reason{}
        , _memo{}
        , _time{}
        , _instigatorID{ 0 }
        , _instigatorKind{ LedgerInstigatorKind::System }
        , _bAllowDebt{ SW_FALSE }
        , _pPolicy{ pPolicy }
    {
    }

    LedgerTransferRequest LedgerTransferRequest::makeWithoutPolicy()
    {
        return LedgerTransferRequest{ static_cast<const ILedgerPolicy*>( nullptr ) };
    }

    void LedgerTransferRequest::addPosting( const LedgerHolder& from, const LedgerHolder& to, const LedgerAssetID& assetID, const int64 amount )
    {
        _listPosting.push_back( LedgerPosting{ from, to, assetID, amount } );
    }

    bool LedgerTransferRequest::isValidReason( string_view reason )
    {
        return StringUtil::isTokenText( reason, LedgerConstant::kMaxReasonSize, "_." );
    }

    bool LedgerHolder::isValidEscrowDomain( string_view domain )
    {
        return StringUtil::isTokenText( domain, LedgerTypesInternal::kMaxEscrowDomainSize, "_" );
    }

    bool LedgerHolder::isValidEscrowToken( string_view token )
    {
        return StringUtil::isTokenText( token, LedgerTypesInternal::kMaxEscrowTokenSize, "_.-" );
    }

    bool LedgerJournalKey::isValidScope( string_view scope )
    {
        return StringUtil::isTokenText( scope, LedgerConstant::kMaxJournalScopeSize, "_." );
    }

    bool LedgerJournalKey::isValid( string_view journalKey )
    {
        if ( journalKey.empty() )
            return false;
        const bool bHasScope = journalKey.find( '/' ) != string_view::npos && journalKey.front() != '/' && journalKey.back() != '/';
        return bHasScope && StringUtil::isTokenText( journalKey, LedgerConstant::kMaxJournalKeySize, "_./-" );
    }

    void LedgerHolder::write( BitWriter& outWriter, const LedgerHolder& holder )
    {
        outWriter.writeVarUint( static_cast<uint64>( holder._kind ) );
        if ( holder._kind == LedgerHolderKind::Account )
        {
            outWriter.writeVarUint( holder._accountID );
        }
        else if ( holder._kind == LedgerHolderKind::Escrow )
        {
            ServiceKeyUtil::writeString( outWriter, holder._escrowDomain );
            ServiceKeyUtil::writeString( outWriter, holder._escrowToken );
        }
    }

    bool LedgerHolder::read( BitReader& reader, LedgerHolder& outHolder )
    {
        const uint64 kind = reader.readVarUint();
        if ( kind >= static_cast<uint64>( LedgerHolderKind::Count ) )
            return false;
        outHolder       = LedgerHolder{};
        outHolder._kind = static_cast<LedgerHolderKind>( kind );
        if ( outHolder._kind == LedgerHolderKind::Account )
        {
            outHolder._accountID = reader.readVarUint();
        }
        else if ( outHolder._kind == LedgerHolderKind::Escrow )
        {
            if ( ServiceKeyUtil::readString( reader, LedgerConstant::kMaxStoredTextSize, outHolder._escrowDomain ) == false )
                return false;
            if ( ServiceKeyUtil::readString( reader, LedgerConstant::kMaxStoredTextSize, outHolder._escrowToken ) == false )
                return false;
        }
        return reader.hasOverflowed() == false && outHolder.isValid();
    }

    void LedgerPosting::write( BitWriter& outWriter, const LedgerPosting& posting )
    {
        LedgerHolder::write( outWriter, posting._from );
        LedgerHolder::write( outWriter, posting._to );
        ServiceKeyUtil::writeString( outWriter, posting._assetID.getText() );
        outWriter.writeVarInt( posting._amount );
    }

    bool LedgerPosting::read( BitReader& reader, LedgerPosting& outPosting )
    {
        if ( LedgerHolder::read( reader, outPosting._from ) == false || LedgerHolder::read( reader, outPosting._to ) == false )
            return false;
        string assetText;
        if ( ServiceKeyUtil::readString( reader, LedgerConstant::kMaxAssetIDSize, assetText ) == false )
            return false;
        optional<LedgerAssetID> assetID = LedgerAssetID::tryParse( assetText ); // 규칙 밖 id 는 받은 바이트의 손상이다
        if ( assetID.has_value() == false )
            return false;
        outPosting._assetID = std::move( *assetID );
        outPosting._amount  = reader.readVarInt();
        return reader.hasOverflowed() == false;
    }
} // namespace sw
