#include "pch.h"

#include "Game/Framework/Runtime/Online/Ledger/LedgerTypes.h"

#include "Core/Container/EnumArray.h"
#include "Core/Encoding/HexUtil.h"
#include "Core/Serialization/BitWriter.h"
#include "Core/String/StringUtil.h"

#include "Game/Framework/Runtime/Online/Store/ServiceKey.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    namespace
    {
        /** @brief 에스크로 보유자 키에서 접두 뒤 `<도메인>.<토큰>` 입니다. 도메인 규칙(`[0-9a-z_]`)에 '.' 이 없어 첫 '.' 이 도메인 끝이다. */
        struct LedgerEscrowKeyShape
        {
            static constexpr const utf8* kLayout = "%s.%s";
        };
        using LedgerEscrowKey = ServiceKey<LedgerEscrowKeyShape>;

        struct LedgerTypesInternal
        {
            static constexpr int32 kMaxEscrowDomainSize = 16;
            static constexpr int32 kMaxEscrowTokenSize  = 64;
            static constexpr utf8  kInstanceSeparator   = '-';

            // 저장된 키의 글 꼴이다. Mint · Sink 는 접두가 키 전체다. 보유자 키는 원장 키(`<보유자 키>/<자산 id>`)의 앞 칸이라 '/' 를 쓰지 않는다.
            static constexpr EnumArray<LedgerHolderKind, string_view> kArrHolderKeyPrefix = makeKeyedEnumTable<LedgerHolderKind, string_view>( {
                {LedgerHolderKind::Account,    "acct."},
                { LedgerHolderKind::Escrow,     "esc."},
                {   LedgerHolderKind::Mint, "sys.mint"},
                {   LedgerHolderKind::Sink, "sys.sink"},
            } );

            // 저장된 자산 id 의 글 꼴이다. 아이템과 인스턴스 아이템은 접두가 같고 이름 꼴(`<정의>-<16 진 16>`)로 가른다.
            static constexpr EnumArray<LedgerAssetKind, string_view> kArrAssetPrefix = makeKeyedEnumTable<LedgerAssetKind, string_view>( {
                {    LedgerAssetKind::Currency,  "cur."},
                {        LedgerAssetKind::Item, "item."},
                {LedgerAssetKind::ItemInstance, "item."},
                {      LedgerAssetKind::Custom,      ""},
            } );

            /** @brief 보유자 키에서 접두 뒤 @p body 를 @p inoutHolder 의 종류가 쓰는 칸에 읽습니다. 꼴이 틀리면 false 입니다. */
            static bool tryReadHolderKeyBody( string_view body, LedgerHolder& inoutHolder )
            {
                switch ( inoutHolder._kind )
                {
                    case LedgerHolderKind::Account:
                    {
                        return ServiceKeyUtil::parseHex64( body, inoutHolder._accountID );
                    }
                    case LedgerHolderKind::Escrow:
                    {
                        return LedgerEscrowKey::tryParse( body, inoutHolder._escrowDomain, inoutHolder._escrowToken );
                    }
                    case LedgerHolderKind::Mint:
                    case LedgerHolderKind::Sink:
                    {
                        return body.empty();
                    }
                    case LedgerHolderKind::Count:
                    {
                        break;
                    }
                }
                return false;
            }

            /** @brief @p name 이 인스턴스 아이템 이름 `<정의>-<16 진 16>` 이면 정의의 길이입니다. */
            static optional<size_t> findInstanceDefSize( string_view name )
            {
                const size_t hexWidth = static_cast<size_t>( ServiceKeyUtil::kHexWidth );
                if ( name.size() < hexWidth + 2 )
                    return nullopt;
                const size_t separator  = name.size() - hexWidth - 1;
                uint64       instanceID = 0;
                const bool   bInstance  = name[separator] == kInstanceSeparator && StringUtil::isTokenText( name.substr( 0, separator ), LedgerAssetID::kMaxItemDefIDSize, "_" ) &&
                                       ServiceKeyUtil::parseHex64( name.substr( separator + 1 ), instanceID ) && instanceID != 0;
                return bInstance ? optional<size_t>{ separator } : nullopt;
            }

            static bool hasKind( string_view text, LedgerAssetKind kind )
            {
                const string_view prefix = kArrAssetPrefix[kind];
                if ( StringUtil::startsWith( text, prefix ) == false )
                    return false;
                const string_view name = text.substr( prefix.size() );
                switch ( kind )
                {
                    case LedgerAssetKind::Currency:
                        return name.empty() == false;
                    case LedgerAssetKind::Item:
                        return name.empty() == false && findInstanceDefSize( name ).has_value() == false;
                    case LedgerAssetKind::ItemInstance:
                        return findInstanceDefSize( name ).has_value();
                    case LedgerAssetKind::Custom:
                        return true;
                    case LedgerAssetKind::Count:
                        break;
                }
                return false;
            }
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

    optional<string> LedgerHolder::tryMakeKey() const
    {
        switch ( _kind )
        {
            case LedgerHolderKind::Account:
            {
                return makeAccountKey( _accountID );
            }
            case LedgerHolderKind::Escrow:
            {
                const optional<LedgerEscrowKey> body = LedgerEscrowKey::tryMake( _escrowDomain, _escrowToken );
                if ( body.has_value() == false )
                    return nullopt; // 도메인이 규칙 밖(`isValid` 가 false)이다
                string key{ LedgerTypesInternal::kArrHolderKeyPrefix[_kind] };
                key.append( body->view() );
                return key;
            }
            case LedgerHolderKind::Mint:
            case LedgerHolderKind::Sink:
            {
                return string{ LedgerTypesInternal::kArrHolderKeyPrefix[_kind] };
            }
            case LedgerHolderKind::Count:
            {
                break;
            }
        }
        return nullopt;
    }

    string LedgerHolder::makeAccountKey( const uint64 accountID )
    {
        string key{ LedgerTypesInternal::kArrHolderKeyPrefix[LedgerHolderKind::Account] };
        ServiceKeyUtil::appendHex64( key, accountID );
        return key;
    }

    optional<LedgerHolder> LedgerHolder::tryParseKey( string_view key )
    {
        for ( const LedgerHolderKind kind : EnumRange<LedgerHolderKind>{} )
        {
            const string_view prefix = LedgerTypesInternal::kArrHolderKeyPrefix[kind];
            if ( StringUtil::startsWith( key, prefix ) == false )
                continue;
            LedgerHolder holder;
            holder._kind = kind;
            if ( LedgerTypesInternal::tryReadHolderKeyBody( key.substr( prefix.size() ), holder ) == false || holder.isValid() == false )
                return nullopt;
            return holder;
        }
        return nullopt;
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

    optional<LedgerAssetID> LedgerAssetID::make( LedgerAssetKind kind, string_view name )
    {
        if ( kind == LedgerAssetKind::Count )
            return nullopt;
        string text{ LedgerTypesInternal::kArrAssetPrefix[kind] };
        text.append( name );
        optional<LedgerAssetID> assetID = tryParse( text );
        if ( assetID.has_value() == false || assetID->getKind() != kind )
            return nullopt;
        return assetID;
    }

    optional<LedgerAssetID> LedgerAssetID::makeItemInstance( string_view defID, uint64 instanceID )
    {
        string name{ defID };
        name.push_back( LedgerTypesInternal::kInstanceSeparator );
        ServiceKeyUtil::appendHex64( name, instanceID );
        return make( LedgerAssetKind::ItemInstance, name );
    }

    LedgerAssetKind LedgerAssetID::getKind() const
    {
        for ( const LedgerAssetKind kind : EnumRange<LedgerAssetKind>{} )
        {
            if ( LedgerTypesInternal::hasKind( _text, kind ) )
                return kind;
        }
        return LedgerAssetKind::Custom; // Custom 이 모든 글을 받으므로 닿지 않는다
    }

    string_view LedgerAssetID::getName() const
    {
        return string_view( _text ).substr( LedgerTypesInternal::kArrAssetPrefix[getKind()].size() );
    }

    LedgerAssetID LedgerAssetID::getDefinitionID() const
    {
        const string_view      name    = getName();
        const optional<size_t> defSize = getKind() == LedgerAssetKind::ItemInstance ? LedgerTypesInternal::findInstanceDefSize( name ) : nullopt;
        if ( defSize.has_value() == false )
            return *this;
        LedgerAssetID definition;
        definition._text = string( LedgerTypesInternal::kArrAssetPrefix[LedgerAssetKind::Item] );
        definition._text.append( name.substr( 0, *defSize ) );
        return definition;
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
        return reader.hasFailed() == false && outHolder.isValid();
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
        return reader.hasFailed() == false;
    }
} // namespace sw
