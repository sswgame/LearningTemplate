#include "pch.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Server/EconomyWorkshopJob.h"

#include "Core/Container/EnumArray.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/DeterministicRandom32.h"
#include "Core/Math/MathUtil.h"
#include "Core/Serialization/BitWriter.h"

#include "Engine/Data/Serialization/Layout/LayoutSerializer.h"

#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/CurrencyCatalog.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Server/EconomyStoreLogic.h"
#include "Game/Framework/Kits/Feature/Online/OnlineCore/Server/ServiceIdempotency.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemWorkshop.h"
#include "Game/Framework/Runtime/Online/Ledger/Server/LedgerStore.h"
#include "Game/Framework/Runtime/Online/Store/Server/ServiceCommitRunner.h"

namespace sw
{
    namespace
    {
        struct EconomyWorkshopJobInternal
        {
            static constexpr const utf8* kIdempotencyScope = "item";

            // 분개 사유다. 모두 `LedgerStore::kWorkshopReasonPrefix` 로 시작해 운영 롤백이 값만 되돌리지 못한다. 마모는 값이 없어 분개를 쓰지 않는다
            static constexpr EnumArray<EconomyWorkshopAction, const utf8*> kArrReason = EnumArray<EconomyWorkshopAction, const utf8*>::makeKeyed( {
                {EconomyWorkshopAction::Enhance, "item.enhance"},
                { EconomyWorkshopAction::Evolve,  "item.evolve"},
                {EconomyWorkshopAction::Devolve, "item.devolve"},
                {   EconomyWorkshopAction::Wear,    "item.wear"},
                { EconomyWorkshopAction::Repair,  "item.repair"},
            } );

            /** @brief 한 번의 시도가 함께 보는 것들입니다. 상태(`_item`)는 이 시도의 연결로 읽어 커밋 조건이 된다. */
            struct Target
            {
                IServiceStoreConnection&       _connection;
                const EconomyWorkshopSettings& _policy;
                const EconomyWorkshopJob&      _input;
                const EconomyLedgerPolicy&     _issuer;
                const ItemDef&                 _def;
                const LedgerItem&              _item;
                LedgerHolder                   _account{};
            };

            static EconomyServiceResult finish( EconomyWorkshopReply& outReply, EconomyServiceResult result )
            {
                outReply._result = result._result;
                return result;
            }

            /** @brief 요청의 지문(메서드 + 와이어 바이트)입니다. 같은 멱등 키로 온 다른 요청을 가린다. */
            static uint64 computeRequestHash( const EconomyWorkshopRequest& request )
            {
                BitWriter  body;
                const bool bWritten = LayoutSerializer::write( request, body );
                return Hasher{}.add( EconomyMethod::UseWorkshop::kID ).add( bWritten ).add( body.getBytes().data(), body.getBytes().size() ).finish();
            }

            /** @brief 저장소를 읽지 않고 거르는 요청 모양 검사입니다. NaN 마모는 두 비교가 거짓이라 걸린다. */
            [[nodiscard]] static bool isWellFormed( const EconomyWorkshopSettings& policy, const EconomyWorkshopJob& input )
            {
                const EconomyWorkshopRequest& request  = input._request;
                const bool                    bCaller  = input._accountID != 0 && input._idempotencyKey.isValid() && LedgerJournalKey::isValid( input._journalKey );
                const bool                    bKnown   = request._action < EconomyWorkshopAction::Count;
                const bool                    bItem    = request._assetID.getKind() == LedgerAssetKind::ItemInstance;
                const bool                    bTarget  = request._action != EconomyWorkshopAction::Evolve || request._targetID.getKind() == LedgerAssetKind::Item;
                const bool                    bInRange = 0.0f < request._wear && request._wear <= policy._maxWearPerReport;
                const bool                    bWear    = request._action != EconomyWorkshopAction::Wear || bInRange;
                const bool                    bValues  = bTarget && bWear;
                return bCaller && bKnown && bItem && bValues;
            }

            /** @brief 비용 · 소각 · 발행을 담을 이동입니다. 메모에 개체 id 를 남겨 내역 · 감사가 무엇을 손봤는지 본다. */
            static LedgerTransferRequest makeRequest( const Target& target )
            {
                LedgerTransferRequest request{ target._issuer };
                request._journalKey     = target._input._journalKey;
                request._reason         = kArrReason[target._input._request._action];
                request._memo           = target._item._assetID.getText();
                request._time           = target._input._now;
                request._instigatorID   = target._input._accountID;
                request._instigatorKind = LedgerInstigatorKind::Player;
                return request;
            }

            /** @brief 재료 아이템 @p itemID 를 @p count 개 소각하는 다리를 붙입니다. id 가 원장 자산이 될 수 없으면(카탈로그 데이터 오류) 오류를 남기고 false 입니다. */
            [[nodiscard]] static bool appendMaterial( const Target& target, const hashed_string& itemID, int64 count, LedgerTransferRequest& inoutRequest )
            {
                const optional<LedgerAssetID> assetID = LedgerAssetID::make( LedgerAssetKind::Item, itemID.c_str() );
                if ( assetID.has_value() == false )
                {
                    SW_LOG_ERROR_ID( "EconomyWorkshopJob.MaterialID", "재료 아이템 '%#' 은 원장 자산 id 가 될 수 없습니다 - 이 작업을 거절합니다", itemID.c_str() );
                    return false;
                }
                inoutRequest.addPosting( target._account, LedgerHolder::makeSink(), *assetID, count );
                return true;
            }

            static void appendPrice( const Target& target, int64 price, LedgerTransferRequest& inoutRequest )
            {
                if ( price > 0 )
                    inoutRequest.addPosting( target._account, LedgerHolder::makeSink(), LedgerAssetID::parseOrEmpty( target._policy._currency ), price ); // 기동이 화폐 카탈로그로 확인한 id 다
            }

            /** @brief 이동을 붙이고 바뀐 잔액을 응답에 담습니다. 다리가 없으면(값 없는 작업) 할 일이 없습니다. */
            [[nodiscard]] static EconomyServiceResult stageLedger( const Target& target, const LedgerTransferRequest& request, ServiceTransaction& inoutTransaction, EconomyWorkshopReply& outReply )
            {
                if ( request._listPosting.empty() )
                    return EconomyResult::Ok;
                LedgerTransferResult ledger;
                const LedgerResult   staged = LedgerStore::stageTransfer( target._connection, request, inoutTransaction, ledger );
                if ( staged != LedgerResult::Ok )
                    return LedgerStore::toRequestResult<EconomyResult>( staged );
                if ( ledger._bReplayed == SW_TRUE )
                    return EconomyServiceResult::fail( OnlineError::kInvalidRequest ); // 멱등 기록에는 없는데 분개만 있다 — 응답을 되살릴 수 없으니 새로 굴리지 않는다
                EconomyStoreLogic::collectAccountBalances( ledger, target._input._accountID, outReply._listBalance );
                return EconomyResult::Ok;
            }

            /** @brief 개체는 그대로 두고 상태만 @p state 로 바꿉니다. */
            [[nodiscard]] static EconomyServiceResult stageState( const Target& target, LedgerItemState state, ServiceTransaction& inoutTransaction, EconomyWorkshopReply& outReply )
            {
                const ServiceStoreResult staged = LedgerStore::stageItemState( target._connection, target._input._accountID, target._item._assetID, state, inoutTransaction );
                if ( staged != ServiceStoreResult::Ok )
                    return EconomyServiceResult::fail( staged == ServiceStoreResult::Invalid ? OnlineError::kInvalidRequest : OnlineError::kUnavailable );
                outReply._item = LedgerItem{ target._item._assetID, std::move( state ) };
                return EconomyResult::Ok;
            }

            /** @brief 파괴된 장비를 소각하고 끼운 것을 돌려주는 다리를 붙입니다. 다리가 상한을 넘으면 false 입니다. */
            [[nodiscard]] static bool appendDestruction( const Target& target, LedgerTransferRequest& inoutRequest )
            {
                inoutRequest.addPosting( target._account, LedgerHolder::makeSink(), target._item._assetID, 1 );
                for ( const LedgerAssetID& socketed : target._item._state._listSocketed )
                {
                    if ( socketed.isEmpty() == false )
                        inoutRequest.addPosting( LedgerHolder::makeMint(), target._account, socketed, 1 );
                }
                return inoutRequest.issueInstances( target._issuer, target._input._randomRoll );
            }

            [[nodiscard]] static EconomyServiceResult stageEnhance( const Target& target, ServiceTransaction& inoutTransaction, EconomyWorkshopReply& outReply )
            {
                LedgerItemState              state  = target._item._state;
                const EnhanceLevelDef* const pLevel = target._input._pItemCatalog->findEnhanceLevel( target._def, state._enhanceLevel + 1 );
                if ( pLevel == nullptr )
                    return EconomyResult::ActionNotAllowed;
                LedgerTransferRequest cost = makeRequest( target );
                for ( const ItemStack& material : pLevel->_materials.getItems() )
                {
                    if ( appendMaterial( target, material._itemID, material._count, cost ) == false )
                        return EconomyResult::ActionNotAllowed;
                }
                appendPrice( target, pLevel->_gold, cost );
                LedgerTransferRequest destruction = cost;
                if ( pLevel->_fail == EnhanceFailResult::Destroy )
                {
                    // 파괴 판만 원장이 거절하면(돌려받을 자리가 없다) 진 굴림이 값 없이 사라져 이길 때까지 공짜로 다시 굴린다 — 굴리기 전에 파괴 판이 들어가는지 본다
                    ServiceTransaction         discarded;
                    EconomyWorkshopReply       unused;
                    const bool                 bFits   = appendDestruction( target, destruction );
                    const EconomyServiceResult allowed = bFits ? stageLedger( target, destruction, discarded, unused ) : EconomyServiceResult::fail( OnlineError::kInvalidRequest );
                    if ( allowed != EconomyResult::Ok )
                        return allowed;
                }
                DeterministicRandom32 random{ DeterministicRandom32::deriveSeed( static_cast<uint32>( target._input._randomRoll ), static_cast<uint32>( target._input._randomRoll >> 32 ) ) };
                outReply._enhance     = ItemWorkshop::rollEnhance( *pLevel, random, state._enhanceLevel, state._enhanceFailCount );
                const bool bDestroyed = outReply._enhance == EnhanceResult::Destroyed;

                const EconomyServiceResult paid = stageLedger( target, bDestroyed ? destruction : cost, inoutTransaction, outReply );
                if ( paid != EconomyResult::Ok || bDestroyed )
                    return paid;
                return stageState( target, std::move( state ), inoutTransaction, outReply );
            }

            /**
             * @brief 개체를 @p targetID 정의의 새 개체로 바꿉니다. 옛 개체를 소각하고 상태를 이어받은 새 개체를 같은 분개로 발행합니다(개체 id 가 정의를 품어 제자리에서 바꿀 수 없다).
             * @details 강화 · 부옵션 · 끼운 것은 남고 내구도는 새 정의의 것이다. 귀속과 남은 이전 횟수는 더 좁은 쪽을 잇는다 — 진화로 거래 제한을 씻지 못한다.
             */
            [[nodiscard]] static EconomyServiceResult stageForm( const Target& target, const LedgerAssetID& targetID, LedgerItemState state, LedgerTransferRequest request,
                                                                 ServiceTransaction& inoutTransaction, EconomyWorkshopReply& outReply )
            {
                const ItemCatalog&    catalog = *target._input._pItemCatalog;
                const ItemDef* const  pForm   = catalog.find( hashed_string( targetID.getName() ) );
                vector<hashed_string> listSocketed;
                for ( const LedgerAssetID& socketed : state._listSocketed )
                {
                    listSocketed.push_back( socketed.isEmpty() ? hashed_string{} : hashed_string( socketed.getName() ) );
                }
                if ( pForm == nullptr || ItemWorkshop::canHoldForm( catalog, target._def, *pForm, listSocketed, state._enhanceLevel ) == false )
                    return EconomyResult::ActionNotAllowed;
                optional<LedgerItem> form = target._issuer.issueItem( targetID.getText(), target._input._randomRoll );
                if ( form.has_value() == false )
                    return EconomyResult::ActionNotAllowed; // 개체로 둘 것이 없는 아이템이 된다
                const LedgerItemState fresh = std::move( form->_state );
                form->_state                = std::move( state );
                form->_state._durability    = fresh._durability;
                if ( fresh._bBound == SW_TRUE )
                    form->_state._bBound = SW_TRUE;
                const bool bWasLimited = form->_state._transferLeft != LedgerItemState::kUnlimitedTransfer;
                const bool bNowLimited = fresh._transferLeft != LedgerItemState::kUnlimitedTransfer;
                if ( bWasLimited && bNowLimited )
                    form->_state._transferLeft = MathUtil::min( form->_state._transferLeft, fresh._transferLeft );
                else if ( bNowLimited )
                    form->_state._transferLeft = fresh._transferLeft;
                request.addPosting( target._account, LedgerHolder::makeSink(), target._item._assetID, 1 );
                request.addPosting( LedgerHolder::makeMint(), target._account, form->_assetID, 1 );
                request._listMintItem.push_back( *form );
                request._previousFormID           = target._item._assetID;
                const EconomyServiceResult staged = stageLedger( target, request, inoutTransaction, outReply );
                if ( staged == EconomyResult::Ok )
                    outReply._item = std::move( *form );
                return staged;
            }

            /** @brief 고른 대상으로 가는, 조건이 맞고 재료를 낼 수 있는 첫 분기로 진화합니다. 서버가 모르는 조건(시간대 · 장소 · 교환 · 친밀도)이 적힌 분기는 맞지 않는다. */
            [[nodiscard]] static EconomyServiceResult stageEvolve( const Target& target, ServiceTransaction& inoutTransaction, EconomyWorkshopReply& outReply )
            {
                const LedgerAssetID& targetID = target._input._request._targetID;
                EvolutionContext     context;
                context._level              = target._item._state._enhanceLevel;
                EconomyServiceResult result = EconomyResult::ActionNotAllowed;
                for ( const EvolutionDef& evolution : target._def._listEvolution )
                {
                    context._itemID = evolution._itemID.key();
                    // 요청의 글로 이름 표를 늘리지 않게 카탈로그 쪽을 자산 id 로 바꿔 견준다
                    if ( LedgerAssetID::make( LedgerAssetKind::Item, evolution._targetID.c_str() ).value_or( LedgerAssetID{} ) != targetID || evolution.isMet( context ) == false )
                        continue;
                    LedgerTransferRequest request   = makeRequest( target );
                    const bool            bTrigger  = evolution._itemID.empty() || appendMaterial( target, evolution._itemID.key(), 1, request );
                    const bool            bMaterial = evolution._materialID.empty() || appendMaterial( target, evolution._materialID.key(), evolution._materialCount, request );
                    if ( bTrigger == false || bMaterial == false )
                        continue;
                    LedgerItemState state = target._item._state;
                    if ( evolution._bRevertible )
                        state._listPastForm.push_back( target._item._assetID.getDefinitionID() );
                    else
                        state._listPastForm.clear();
                    result = stageForm( target, targetID, std::move( state ), std::move( request ), inoutTransaction, outReply );
                    if ( result.hasError( OnlineError::kInsufficientFunds ) == false )
                        return result;
                }
                return result;
            }

            [[nodiscard]] static EconomyServiceResult stageDevolve( const Target& target, ServiceTransaction& inoutTransaction, EconomyWorkshopReply& outReply )
            {
                LedgerItemState state = target._item._state;
                if ( state._listPastForm.empty() )
                    return EconomyResult::ActionNotAllowed;
                const LedgerAssetID pastID = state._listPastForm.back();
                state._listPastForm.pop_back();
                return stageForm( target, pastID, std::move( state ), makeRequest( target ), inoutTransaction, outReply );
            }

            // shortcut: 전투는 클라이언트가 판정하므로 닳지 않았다고 숨기는 것은 막지 못한다, 서버 권위 전투가 서면 서버가 스스로 마모를 적는다
            [[nodiscard]] static EconomyServiceResult stageWear( const Target& target, ServiceTransaction& inoutTransaction, EconomyWorkshopReply& outReply )
            {
                if ( target._def._maxDurability <= 0.0f )
                    return EconomyResult::ActionNotAllowed; // 닳지 않는 장비다
                LedgerItemState state = target._item._state;
                state._durability     = MathUtil::max( state._durability - target._input._request._wear, 0.0f );
                return stageState( target, std::move( state ), inoutTransaction, outReply );
            }

            [[nodiscard]] static EconomyServiceResult stageRepair( const Target& target, ServiceTransaction& inoutTransaction, EconomyWorkshopReply& outReply )
            {
                LedgerItemState state   = target._item._state;
                const float32   missing = target._def._maxDurability - state._durability;
                if ( missing <= 0.0f )
                    return EconomyResult::ActionNotAllowed;
                LedgerTransferRequest cost = makeRequest( target );
                appendPrice( target, target._policy.computeRepairPrice( missing ), cost );
                const EconomyServiceResult paid = stageLedger( target, cost, inoutTransaction, outReply );
                if ( paid != EconomyResult::Ok )
                    return paid;
                state._durability = target._def._maxDurability;
                return stageState( target, std::move( state ), inoutTransaction, outReply );
            }

            [[nodiscard]] static EconomyServiceResult stageAction( const Target& target, ServiceTransaction& inoutTransaction, EconomyWorkshopReply& outReply )
            {
                switch ( target._input._request._action )
                {
                    case EconomyWorkshopAction::Enhance:
                        return stageEnhance( target, inoutTransaction, outReply );
                    case EconomyWorkshopAction::Evolve:
                        return stageEvolve( target, inoutTransaction, outReply );
                    case EconomyWorkshopAction::Devolve:
                        return stageDevolve( target, inoutTransaction, outReply );
                    case EconomyWorkshopAction::Wear:
                        return stageWear( target, inoutTransaction, outReply );
                    case EconomyWorkshopAction::Repair:
                        return stageRepair( target, inoutTransaction, outReply );
                    case EconomyWorkshopAction::Count:
                        break;
                }
                return EconomyServiceResult::fail( OnlineError::kInvalidRequest );
            }

            /** @brief 저장된 응답이 있으면 그 결과, 처음 보는 요청이면 비어 있습니다. */
            [[nodiscard]] static optional<EconomyServiceResult> findReplay( IServiceStoreConnection& connection, const ServiceIdempotentRequest& idempotent, EconomyWorkshopReply& outReply )
            {
                vector<uint8>            storedReply;
                const ServiceStoreResult found = ServiceIdempotency::findReply( connection, idempotent, storedReply );
                if ( found == ServiceStoreResult::NotFound )
                    return nullopt;
                if ( found != ServiceStoreResult::Ok )
                    return EconomyServiceResult::fail( found == ServiceStoreResult::Invalid ? OnlineError::kInvalidRequest : OnlineError::kUnavailable );
                if ( LayoutSerializer::read( storedReply.data(), static_cast<int32>( storedReply.size() ), outReply ) != LayoutReadResult::Ok )
                {
                    SW_LOG_ERROR_ID( "EconomyWorkshopJob.StoredReply", "작업장 멱등 기록의 응답을 읽지 못했습니다 - 이미 처리한 요청이라 다시 하지 않습니다" );
                    return EconomyServiceResult::fail( OnlineError::kUnavailable );
                }
                outReply._bReplayed = SW_TRUE;
                return EconomyServiceResult{ EconomyResult::Ok };
            }

            [[nodiscard]] static optional<EconomyServiceResult> attemptJob( ServiceCommitAttempt& attempt, const CurrencyCatalog& currencies, const EconomyWorkshopSettings& policy,
                                                                            const EconomyWorkshopJob& input, const ServiceIdempotentRequest& idempotent, EconomyWorkshopReply& outReply )
            {
                outReply = EconomyWorkshopReply{};
                if ( const optional<EconomyServiceResult> replayed = findReplay( attempt, idempotent, outReply ) )
                    return replayed;
                const LedgerHolder account = LedgerHolder::makeAccount( input._accountID );
                LedgerItem         item{ input._request._assetID, {} };
                LedgerBalance      owned;
                if ( LedgerStore::readBalance( attempt, account, item._assetID, owned ) != ServiceStoreResult::Ok )
                    return EconomyServiceResult::fail( OnlineError::kUnavailable );
                if ( owned._amount != 1 )
                    return EconomyServiceResult{ EconomyResult::ItemNotOwned };
                if ( LedgerStore::readItem( attempt, item._assetID, item._state ) != ServiceStoreResult::Ok )
                    return EconomyServiceResult::fail( OnlineError::kUnavailable ); // 잔액이 있는 개체는 레코드가 있다
                const ItemDef* const pDef = input._pItemCatalog->find( hashed_string( item._assetID.getDefinitionID().getName() ) );
                if ( pDef == nullptr )
                    return EconomyServiceResult{ EconomyResult::ActionNotAllowed };

                const EconomyLedgerPolicy  issuer{ currencies.getLedgerPolicy(), input._pItemCatalog };
                const Target               target{ attempt, policy, input, issuer, *pDef, item, account };
                ServiceTransaction         transaction;
                const EconomyServiceResult staged = stageAction( target, transaction, outReply );
                if ( staged != EconomyResult::Ok )
                {
                    outReply = EconomyWorkshopReply{}; // 거절한 일의 굴림을 알리지 않는다
                    return staged;
                }
                BitWriter replyWriter;
                if ( LayoutSerializer::write( outReply, replyWriter ) == false )
                    return EconomyServiceResult::fail( OnlineError::kUnavailable );
                const ServiceStoreResult committed = ServiceIdempotency::commit( attempt, transaction, idempotent, input._now, replyWriter.releaseBytes() );
                if ( committed == ServiceStoreResult::Conflict )
                    return nullopt; // 다음 시도의 멱등 기록 확인이 "이미 됐다" 를 가려 준다
                if ( committed != ServiceStoreResult::Ok )
                    return EconomyServiceResult::fail( committed == ServiceStoreResult::Invalid ? OnlineError::kInvalidRequest : OnlineError::kUnavailable );
                return EconomyServiceResult{ EconomyResult::Ok };
            }
        };
    } // namespace

    EconomyServiceResult EconomyWorkshopJob::execute( IServiceStoreConnection& connection, const CurrencyCatalog& currencies, const EconomyWorkshopSettings& policy,
                                                      EconomyWorkshopReply& outReply ) const
    {
        using Internal = EconomyWorkshopJobInternal;
        outReply       = EconomyWorkshopReply{};
        if ( policy.isEnabled() == false || _pItemCatalog == nullptr )
            return Internal::finish( outReply, EconomyResult::WorkshopClosed );
        if ( Internal::isWellFormed( policy, *this ) == false )
            return Internal::finish( outReply, EconomyServiceResult::fail( OnlineError::kInvalidRequest ) );
        const EconomyWorkshopAction action       = _request._action;
        const bool                  bNeedsRandom = action == EconomyWorkshopAction::Enhance || action == EconomyWorkshopAction::Evolve || action == EconomyWorkshopAction::Devolve;
        if ( bNeedsRandom && _bRandomReady != SW_TRUE )
            return Internal::finish( outReply, EconomyServiceResult::fail( OnlineError::kUnavailable ) );
        const ServiceIdempotentRequest idempotent{ _accountID, Internal::kIdempotencyScope, _idempotencyKey, Internal::computeRequestHash( _request ) };
        return Internal::finish( outReply, ServiceCommitRunner::run<EconomyServiceResult>( connection, "Economy.UseWorkshop", [&]( ServiceCommitAttempt& attempt )
        { return Internal::attemptJob( attempt, currencies, policy, *this, idempotent, outReply ); } ) );
    }
} // namespace sw
