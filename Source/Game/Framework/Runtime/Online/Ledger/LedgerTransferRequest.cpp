#include "pch.h"

#include "Game/Framework/Runtime/Online/Ledger/LedgerTransferRequest.h"

#include "Core/Container/EnumArray.h"
#include "Core/Encoding/HexUtil.h"
#include "Core/Hash/RandomMix.h"
#include "Core/Math/BitUtil.h"
#include "Core/Math/MathUtil.h"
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
        struct LedgerEscrowKeyLayout
        {
            static constexpr const utf8* kLayout = "%s.%s";
        };
        using LedgerEscrowKey = ServiceKey<LedgerEscrowKeyLayout>;

        struct LedgerTransferRequestInternal
        {
            static constexpr int32 kMaxEscrowDomainSize = 16;
            static constexpr int32 kMaxEscrowTokenSize  = 64;
            static constexpr utf8  kInstanceSeparator   = '-';

            // 저장된 키의 글 꼴이다. Mint · Sink 는 접두가 키 전체다. 보유자 키는 원장 키(`<보유자 키>/<자산 id>`)의 앞 칸이라 '/' 를 쓰지 않는다.
            static constexpr EnumArray<LedgerHolderType, string_view> kArrHolderKeyPrefix = EnumArray<LedgerHolderType, string_view>::makeKeyed( {
                {LedgerHolderType::Account,    "acct."},
                { LedgerHolderType::Escrow,     "esc."},
                {   LedgerHolderType::Mint, "sys.mint"},
                {   LedgerHolderType::Sink, "sys.sink"},
            } );

            // 저장된 자산 id 의 글 꼴이다. 아이템과 인스턴스 아이템은 접두가 같고 이름 꼴(`<정의>-<16 진 16>`)로 가른다.
            static constexpr EnumArray<LedgerAssetType, string_view> kArrAssetPrefix = EnumArray<LedgerAssetType, string_view>::makeKeyed( {
                {    LedgerAssetType::Currency,  "cur."},
                {        LedgerAssetType::Item, "item."},
                {LedgerAssetType::ItemInstance, "item."},
                {      LedgerAssetType::Custom,      ""},
            } );

            /** @brief 보유자 키에서 접두 뒤 @p body 를 @p inoutHolder 의 종류가 쓰는 칸에 읽습니다. 꼴이 틀리면 false 입니다. */
            static bool tryReadHolderKeyBody( string_view body, LedgerHolder& inoutHolder )
            {
                switch ( inoutHolder._type )
                {
                    case LedgerHolderType::Account:
                    {
                        return ServiceKeyUtil::parseHex64( body, inoutHolder._accountID );
                    }
                    case LedgerHolderType::Escrow:
                    {
                        return LedgerEscrowKey::tryParse( body, inoutHolder._escrowDomain, inoutHolder._escrowToken );
                    }
                    case LedgerHolderType::Mint:
                    case LedgerHolderType::Sink:
                    {
                        return body.empty();
                    }
                    case LedgerHolderType::Count:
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

            static bool hasType( string_view text, LedgerAssetType type )
            {
                const string_view prefix = kArrAssetPrefix[type];
                if ( StringUtil::startsWith( text, prefix ) == false )
                    return false;
                const string_view name = text.substr( prefix.size() );
                switch ( type )
                {
                    case LedgerAssetType::Currency:
                        return name.empty() == false;
                    case LedgerAssetType::Item:
                        return name.empty() == false && findInstanceDefSize( name ).has_value() == false;
                    case LedgerAssetType::ItemInstance:
                        return findInstanceDefSize( name ).has_value();
                    case LedgerAssetType::Custom:
                        return true;
                    case LedgerAssetType::Count:
                        break;
                }
                return false;
            }
        };
    } // namespace

    LedgerHolder LedgerHolder::makeAccount( uint64 accountID )
    {
        LedgerHolder holder;
        holder._type      = LedgerHolderType::Account;
        holder._accountID = accountID;
        return holder;
    }

    LedgerHolder LedgerHolder::makeEscrow( string_view domain, string_view token )
    {
        LedgerHolder holder;
        holder._type         = LedgerHolderType::Escrow;
        holder._escrowDomain = string( domain );
        holder._escrowToken  = string( token );
        return holder;
    }

    LedgerHolder LedgerHolder::makeMint()
    {
        LedgerHolder holder;
        holder._type = LedgerHolderType::Mint;
        return holder;
    }

    LedgerHolder LedgerHolder::makeSink()
    {
        LedgerHolder holder;
        holder._type = LedgerHolderType::Sink;
        return holder;
    }

    bool LedgerHolder::isValid() const
    {
        switch ( _type )
        {
            case LedgerHolderType::Account:
                return _accountID != 0;
            case LedgerHolderType::Escrow:
                return isValidEscrowDomain( _escrowDomain ) && isValidEscrowToken( _escrowToken );
            case LedgerHolderType::Mint:
            case LedgerHolderType::Sink:
                return true;
            case LedgerHolderType::Count:
                return false;
        }
        return false;
    }

    optional<string> LedgerHolder::tryMakeKey() const
    {
        switch ( _type )
        {
            case LedgerHolderType::Account:
            {
                return makeAccountKey( _accountID );
            }
            case LedgerHolderType::Escrow:
            {
                const optional<LedgerEscrowKey> body = LedgerEscrowKey::tryMake( _escrowDomain, _escrowToken );
                if ( body.has_value() == false )
                    return nullopt; // 도메인이 규칙 밖(`isValid` 가 false)이다
                string key{ LedgerTransferRequestInternal::kArrHolderKeyPrefix[_type] };
                key.append( body->view() );
                return key;
            }
            case LedgerHolderType::Mint:
            case LedgerHolderType::Sink:
            {
                return string{ LedgerTransferRequestInternal::kArrHolderKeyPrefix[_type] };
            }
            case LedgerHolderType::Count:
            {
                break;
            }
        }
        return nullopt;
    }

    string LedgerHolder::makeAccountKey( const uint64 accountID )
    {
        string key{ LedgerTransferRequestInternal::kArrHolderKeyPrefix[LedgerHolderType::Account] };
        ServiceKeyUtil::appendHex64( key, accountID );
        return key;
    }

    optional<LedgerHolder> LedgerHolder::tryParseKey( string_view key )
    {
        for ( const LedgerHolderType type : EnumRange<LedgerHolderType>{} )
        {
            const string_view prefix = LedgerTransferRequestInternal::kArrHolderKeyPrefix[type];
            if ( StringUtil::startsWith( key, prefix ) == false )
                continue;
            LedgerHolder holder;
            holder._type = type;
            if ( LedgerTransferRequestInternal::tryReadHolderKeyBody( key.substr( prefix.size() ), holder ) == false || holder.isValid() == false )
                return nullopt;
            return holder;
        }
        return nullopt;
    }

    bool LedgerHolder::operator==( const LedgerHolder& other ) const
    {
        if ( _type != other._type )
            return false;
        switch ( _type )
        {
            case LedgerHolderType::Account:
                return _accountID == other._accountID;
            case LedgerHolderType::Escrow:
                return _escrowDomain == other._escrowDomain && _escrowToken == other._escrowToken;
            case LedgerHolderType::Mint:
            case LedgerHolderType::Sink:
            case LedgerHolderType::Count:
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

    bool LedgerJournalKey::tryMakeFromToken( string_view scope, string_view token, string& outKey )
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
        return LedgerHolder::makeAccountKey( accountID ); // 계정 분개 범위는 그 계정의 보유자 키와 같은 글이다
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

    optional<LedgerAssetID> LedgerAssetID::make( LedgerAssetType type, string_view name )
    {
        if ( type == LedgerAssetType::Count )
            return nullopt;
        string text{ LedgerTransferRequestInternal::kArrAssetPrefix[type] };
        text.append( name );
        optional<LedgerAssetID> assetID = tryParse( text );
        if ( assetID.has_value() == false || assetID->getType() != type )
            return nullopt;
        return assetID;
    }

    optional<LedgerAssetID> LedgerAssetID::makeItemInstance( string_view defID, uint64 instanceID )
    {
        string name{ defID };
        name.push_back( LedgerTransferRequestInternal::kInstanceSeparator );
        ServiceKeyUtil::appendHex64( name, instanceID );
        return make( LedgerAssetType::ItemInstance, name );
    }

    LedgerAssetType LedgerAssetID::getType() const
    {
        for ( const LedgerAssetType type : EnumRange<LedgerAssetType>{} )
        {
            if ( LedgerTransferRequestInternal::hasType( _text, type ) )
                return type;
        }
        return LedgerAssetType::Custom; // Custom 이 모든 글을 받으므로 닿지 않는다
    }

    string_view LedgerAssetID::getName() const
    {
        return string_view( _text ).substr( LedgerTransferRequestInternal::kArrAssetPrefix[getType()].size() );
    }

    LedgerAssetID LedgerAssetID::getDefinitionID() const
    {
        const string_view      name    = getName();
        const optional<size_t> defSize = getType() == LedgerAssetType::ItemInstance ? LedgerTransferRequestInternal::findInstanceDefSize( name ) : nullopt;
        if ( defSize.has_value() == false )
            return *this;
        LedgerAssetID definition;
        definition._text = string( LedgerTransferRequestInternal::kArrAssetPrefix[LedgerAssetType::Item] );
        definition._text.append( name.substr( 0, *defSize ) );
        return definition;
    }

    optional<uint64> LedgerAssetID::getInstanceID() const
    {
        if ( getType() != LedgerAssetType::ItemInstance )
            return nullopt;
        const string_view name       = getName();
        uint64            instanceID = 0;
        const bool        bRead      = ServiceKeyUtil::parseHex64( name.substr( name.size() - ServiceKeyUtil::kHexWidth ), instanceID );
        return bRead ? optional<uint64>{ instanceID } : nullopt;
    }

    bool LedgerAssetID::isValidAmount( int64 amount ) const
    {
        if ( _text.empty() )
            return false;
        if ( getType() == LedgerAssetType::ItemInstance )
            return amount == 1;
        return 1 <= amount && amount <= LedgerConstant::kMaxAmount;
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
        , _instigatorType{ LedgerInstigatorType::System }
        , _bAllowDebt{ SW_FALSE }
        , _bOwnerStorage{ SW_FALSE }
        , _listMintItem{}
        , _previousFormID{}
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

    bool LedgerTransferRequest::issueInstances( const ILedgerPolicy& policy, const uint64 seed )
    {
        vector<LedgerPosting> listPosting;
        vector<LedgerItem>    listMintItem = _listMintItem;
        uint64                issuedCount  = 0;
        for ( const LedgerPosting& posting : _listPosting )
        {
            if ( posting._from._type != LedgerHolderType::Mint || policy.needsInstance( posting._assetID.getText() ) == false )
            {
                listPosting.push_back( posting );
                continue;
            }
            const bool bAmount = 1 <= posting._amount && posting._amount <= LedgerConstant::kMaxPostingCount;
            if ( seed == 0 || bAmount == false )
                return false;
            for ( int64 index = 0; index < posting._amount; ++index )
            {
                optional<LedgerItem> item = policy.issueItem( posting._assetID.getText(), RandomMix::mix64( seed + ++issuedCount * RandomMix::kGoldenRatio64 ) );
                if ( item.has_value() == false )
                    return false;
                listPosting.push_back( LedgerPosting{ posting._from, posting._to, item->_assetID, 1 } );
                listMintItem.push_back( std::move( *item ) );
            }
        }
        if ( listPosting.size() > static_cast<size_t>( LedgerConstant::kMaxPostingCount ) )
            return false;
        _listPosting  = std::move( listPosting );
        _listMintItem = std::move( listMintItem );
        return true;
    }

    int32 LedgerTransferRequest::computeIssuePostingCount( const ILedgerPolicy& policy, const vector<LedgerAssetAmount>& listAsset )
    {
        constexpr int64 kOverLimit   = LedgerConstant::kMaxPostingCount + 1;
        int64           postingCount = 0;
        for ( const LedgerAssetAmount& asset : listAsset )
        {
            postingCount += policy.needsInstance( asset._assetID.getText() ) ? MathUtil::clamp( asset._amount, static_cast<int64>( 1 ), kOverLimit ) : 1; // 0 이하 수량은 보내기 검사가 거절한다
            postingCount = MathUtil::min( postingCount, kOverLimit );
        }
        return static_cast<int32>( postingCount );
    }

    bool LedgerTransferRequest::isValidReason( string_view reason )
    {
        return StringUtil::isTokenText( reason, LedgerConstant::kMaxReasonSize, "_." );
    }

    bool LedgerHolder::isValidEscrowDomain( string_view domain )
    {
        return StringUtil::isTokenText( domain, LedgerTransferRequestInternal::kMaxEscrowDomainSize, "_" );
    }

    bool LedgerHolder::isValidEscrowToken( string_view token )
    {
        return StringUtil::isTokenText( token, LedgerTransferRequestInternal::kMaxEscrowTokenSize, "_.-" );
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
        outWriter.writeVarUint( static_cast<uint64>( holder._type ) );
        if ( holder._type == LedgerHolderType::Account )
        {
            outWriter.writeVarUint( holder._accountID );
        }
        else if ( holder._type == LedgerHolderType::Escrow )
        {
            ServiceKeyUtil::writeString( outWriter, holder._escrowDomain );
            ServiceKeyUtil::writeString( outWriter, holder._escrowToken );
        }
    }

    void LedgerPosting::write( BitWriter& outWriter, const LedgerPosting& posting )
    {
        LedgerHolder::write( outWriter, posting._from );
        LedgerHolder::write( outWriter, posting._to );
        ServiceKeyUtil::writeString( outWriter, posting._assetID.getText() );
        outWriter.writeVarInt( posting._amount );
    }

    bool LedgerItemState::isValid() const
    {
        const bool bLevel  = 0 <= _enhanceLevel && _enhanceLevel <= kMaxEnhanceLevel;
        const bool bCounts = _listSocketed.size() <= static_cast<size_t>( kMaxSockets ) && _enhanceFailCount >= 0;
        const bool bLists  = _listOption.size() <= static_cast<size_t>( kMaxOptionLines ) && _listPastForm.size() <= static_cast<size_t>( kMaxPastForms );
        const bool bWear   = 0.0f <= _durability && _durability <= kMaxDurability; // NaN 도 여기서 걸린다
        const bool bLimits = _declinedLevel >= 0 && _transferLeft >= kUnlimitedTransfer;
        if ( bLevel == false || bCounts == false )
            return false;
        const bool bExtraOk = bLists && bWear;
        if ( bExtraOk == false || bLimits == false )
            return false;
        for ( const LedgerAssetID& socketed : _listSocketed )
        {
            if ( socketed.isEmpty() == false && socketed.getType() != LedgerAssetType::Item )
                return false;
        }
        for ( const LedgerItemOption& option : _listOption )
        {
            if ( option._id.empty() || option._id.size() > static_cast<size_t>( LedgerItemOption::kMaxIDSize ) )
                return false;
        }
        for ( const LedgerAssetID& pastForm : _listPastForm )
        {
            if ( pastForm.getType() != LedgerAssetType::Item )
                return false;
        }
        return true;
    }

    void LedgerItemState::write( BitWriter& outWriter, const LedgerItemState& state )
    {
        outWriter.writeVarUint( state._listSocketed.size() );
        for ( const LedgerAssetID& socketed : state._listSocketed )
        {
            ServiceKeyUtil::writeString( outWriter, socketed.getText() );
        }
        outWriter.writeVarInt( state._enhanceLevel );
        outWriter.writeVarInt( state._enhanceFailCount );
        outWriter.writeBool( state._bBound == SW_TRUE );
        outWriter.writeVarUint( state._listOption.size() );
        for ( const LedgerItemOption& option : state._listOption )
        {
            ServiceKeyUtil::writeString( outWriter, option._id );
            outWriter.writeVarInt( option._value );
        }
        outWriter.writeVarUint( state._listPastForm.size() );
        for ( const LedgerAssetID& pastForm : state._listPastForm )
        {
            ServiceKeyUtil::writeString( outWriter, pastForm.getText() );
        }
        outWriter.writeVarInt( state._declinedLevel );
        outWriter.writeBits( BitUtil::floatToBits( state._durability ), kDurabilityBitCount );
        outWriter.writeVarInt( state._transferLeft );
    }

    bool LedgerItemState::isSame( const LedgerItemState& left, const LedgerItemState& right )
    {
        BitWriter leftWriter;
        BitWriter rightWriter;
        write( leftWriter, left );
        write( rightWriter, right );
        return leftWriter.getBytes() == rightWriter.getBytes();
    }
} // namespace sw
