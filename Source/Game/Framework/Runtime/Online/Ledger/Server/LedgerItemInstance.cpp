#include "pch.h"

#include "Game/Framework/Runtime/Online/Ledger/Server/LedgerItemInstance.h"

#include "Core/String/StringUtil.h"

#include "Game/Framework/Runtime/Online/Ledger/Server/Ledger.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceRecordCodec.h"
#include "Game/Framework/Runtime/Online/Store/ServiceKeyUtil.h"

namespace sw
{
    namespace
    {
        struct LedgerItemInstanceInternal
        {
            static constexpr string_view kPrefix    = "item.";
            static constexpr utf8        kSeparator = '-';
            static constexpr int32       kHexWidth  = 16;

            static bool isDefText( string_view text )
            {
                return StringUtil::isTokenText( text, LedgerItemInstance::kMaxDefIDSize, "_" );
            }

            /** @brief 아이템 하나를 옮기는 원장 요청입니다. @p assetID 가 원장 규칙 밖이면 비어 있습니다. */
            static optional<LedgerTransferRequest> makeTransfer( const LedgerHolder& from, const LedgerHolder& to, string_view assetID, string_view journalKey,
                                                                 string_view reason, UnixMilliseconds now )
            {
                const optional<LedgerAssetID> parsed = LedgerAssetID::tryParse( assetID );
                if ( parsed.has_value() == false )
                    return nullopt;
                LedgerTransferRequest request = LedgerTransferRequest::makeWithoutPolicy(); // 인스턴스 아이템은 상한이 1 로 정해져 있어 정책을 보지 않는다
                request._journalKey           = string( journalKey );
                request._reason               = string( reason );
                request._time                 = now;
                request._instigatorKind       = LedgerInstigatorKind::System;
                request.addPosting( from, to, *parsed, 1 );
                return request;
            }
        };
    } // namespace
} // namespace sw

namespace sw
{
    const ServiceRecordTable<LedgerItemState>& LedgerItemInstance::getStateTable()
    {
        static const ServiceRecordTable<LedgerItemState> s_table{ "item_state" };
        return s_table;
    }

    bool LedgerItemInstance::makeAssetID( string_view defID, uint64 instanceID, string& outAssetID )
    {
        using Internal = LedgerItemInstanceInternal;
        if ( Internal::isDefText( defID ) == false || instanceID == 0 )
            return false;
        outAssetID.assign( Internal::kPrefix );
        outAssetID.append( defID );
        outAssetID.push_back( Internal::kSeparator );
        ServiceKeyUtil::appendHex64( outAssetID, instanceID );
        return true;
    }

    bool LedgerItemInstance::isInstanceAssetID( string_view assetID )
    {
        using Internal           = LedgerItemInstanceInternal;
        const size_t minimumSize = Internal::kPrefix.size() + 2 + static_cast<size_t>( Internal::kHexWidth );
        if ( StringUtil::startsWith( assetID, Internal::kPrefix ) == false || assetID.size() < minimumSize )
            return false;
        const size_t separator = assetID.size() - static_cast<size_t>( Internal::kHexWidth ) - 1;
        if ( assetID[separator] != Internal::kSeparator )
            return false;
        uint64 instanceID = 0;
        return Internal::isDefText( assetID.substr( Internal::kPrefix.size(), separator - Internal::kPrefix.size() ) ) &&
               ServiceKeyUtil::parseHex64( assetID.substr( separator + 1 ), instanceID ) && instanceID != 0;
    }

    bool LedgerItemInstance::isValidAmount( string_view assetID, int64 amount )
    {
        if ( isInstanceAssetID( assetID ) )
            return amount == 1; // 인스턴스 아이템은 상태 레코드가 하나씩 따라간다
        return 1 <= amount && amount <= LedgerConstant::kMaxAmount;
    }

    bool LedgerItemInstance::isValidState( const LedgerItemState& state )
    {
        const bool bDurabilityOk = 0 <= state._durability && state._durability <= state._maxDurability;
        const bool bEnhanceOk    = 0 <= state._enhanceLevel && state._enhanceLevel <= kMaxEnhanceLevel;
        return isInstanceAssetID( state._assetID ) && bDurabilityOk && bEnhanceOk;
    }

    LedgerResult LedgerItemInstance::stageCreate( IServiceStoreConnection& connection, const LedgerHolder& ownerHolder, const LedgerItemState& state, string_view journalKey,
                                                  string_view reason, UnixMilliseconds now, ServiceTransaction& inoutTransaction )
    {
        if ( isValidState( state ) == false )
            return LedgerResult::Invalid;
        ServiceRecord            existing;
        const ServiceStoreResult existingRead = connection.readRecord( getStateTable(), state._assetID, existing );
        if ( existingRead == ServiceStoreResult::Ok )
            return LedgerResult::Invalid; // 같은 id 의 아이템이 이미 있다. 동시에 만들면 상태 레코드의 "없어야 함" 이 하나만 통과시킨다
        if ( existingRead != ServiceStoreResult::NotFound )
            return LedgerResult::Unavailable;
        vector<uint8> probe; // 원장 이동을 붙이기 전에 상태를 표 형식으로 쓸 수 있는지 본다
        if ( getStateTable().encode( state, probe ) == false )
            return LedgerResult::Invalid;
        const optional<LedgerTransferRequest> request = LedgerItemInstanceInternal::makeTransfer( LedgerHolder::makeMint(), ownerHolder, state._assetID, journalKey, reason, now );
        if ( request.has_value() == false )
            return LedgerResult::Invalid;
        LedgerTransferResult result;
        const LedgerResult   staged = Ledger::stageTransfer( connection, *request, inoutTransaction, result );
        if ( staged != LedgerResult::Ok || result._bReplayed == SW_TRUE )
            return staged; // 다시 온 만들기는 상태를 두 번 쓰지 않는다
        inoutTransaction.put( getStateTable(), state._assetID, state, ServiceRecord::kAbsentVersion );
        return LedgerResult::Ok;
    }

    LedgerResult LedgerItemInstance::stageDestroy( IServiceStoreConnection& connection, const LedgerHolder& ownerHolder, string_view assetID, string_view journalKey,
                                                   string_view reason, UnixMilliseconds now, ServiceTransaction& inoutTransaction )
    {
        if ( isInstanceAssetID( assetID ) == false )
            return LedgerResult::Invalid;
        LedgerItemState          state;
        uint64                   version = 0;
        const ServiceStoreResult read    = readState( connection, assetID, state, version );
        if ( read != ServiceStoreResult::Ok )
            return read == ServiceStoreResult::Unavailable ? LedgerResult::Unavailable : LedgerResult::Invalid;
        const optional<LedgerTransferRequest> request = LedgerItemInstanceInternal::makeTransfer( ownerHolder, LedgerHolder::makeSink(), assetID, journalKey, reason, now );
        if ( request.has_value() == false )
            return LedgerResult::Invalid;
        LedgerTransferResult result;
        const LedgerResult   staged = Ledger::stageTransfer( connection, *request, inoutTransaction, result );
        if ( staged != LedgerResult::Ok || result._bReplayed == SW_TRUE )
            return staged;
        inoutTransaction.erase( getStateTable(), assetID, version );
        return LedgerResult::Ok;
    }

    ServiceStoreResult LedgerItemInstance::readState( IServiceStoreConnection& connection, string_view assetID, LedgerItemState& outState, uint64& outVersion )
    {
        outVersion                       = 0;
        uint64                   version = ServiceRecord::kAbsentVersion;
        const ServiceStoreResult read    = getStateTable().read( connection, assetID, outState, &version );
        if ( read == ServiceStoreResult::Corrupt )
            return ServiceStoreResult::Invalid;
        if ( read != ServiceStoreResult::Ok )
            return read;
        if ( isValidState( outState ) == false )
            return ServiceStoreResult::Invalid;
        outVersion = version;
        return ServiceStoreResult::Ok;
    }

    bool LedgerItemInstance::stageWriteState( ServiceTransaction& inoutTransaction, const LedgerItemState& state, uint64 version )
    {
        if ( isValidState( state ) == false || version == ServiceRecord::kAbsentVersion )
            return false;
        return inoutTransaction.tryPut( getStateTable(), state._assetID, state, version );
    }
} // namespace sw
