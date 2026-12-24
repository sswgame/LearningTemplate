#include "pch.h"

#include "Game/Samples/Hub/Online/Client/HubOnlineCounterComponent.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Log/Logger.h"
#include "Core/String/StringBuilder.h"

#include "Engine/UI/UISubsystem.h"
#include "Engine/World/Object/GameObject/GameObject.h"

#include "Game/Framework/Kits/Feature/Online/Account/Runtime/AccountClient.h"
#include "Game/Framework/Kits/Feature/Online/Economy/Runtime/EconomyClient.h"
#include "Game/Framework/Kits/Feature/Online/Mailbox/Runtime/MailboxClient.h"
#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Gameplay/Interaction/InteractableComponent.h"
#include "Game/Framework/Runtime/Online/Service/OnlineSessionSubsystem.h"
#include "Game/Samples/Hub/Online/HubOnlineFlow.h"

namespace sw
{
    namespace
    {
        struct HubOnlineCounterInternal
        {
            static constexpr const utf8* kPostKind  = "Post";
            static constexpr const utf8* kStashKind = "Stash";

            static bool isLoggedIn( const OnlineSessionSubsystem* pSession )
            {
                const AccountClient* const pAccount = pSession != nullptr ? pSession->find<AccountClient>() : nullptr;
                return pAccount != nullptr && pAccount->isLoggedIn();
            }
        };
    } // namespace

    HubOnlineCounterComponent::HubOnlineCounterComponent( GameObject& owner )
        : Component{ owner }
        , _listRow{}
        , _listShownParcel{}
        , _listShownRecipient{}
        , _screen{}
        , _usedSubscription{}
    {
        setCanEverTick( false );
    }

    HubOnlineCounterComponent::~HubOnlineCounterComponent() = default;

    void HubOnlineCounterComponent::onBeginPlay()
    {
        Component::onBeginPlay();
        _usedSubscription     = InteractableComponent::listenCompleted<&HubOnlineCounterComponent::handleUsed>( *this );
        const bool bKnownKind = isPost() || _kind == hashed_string( HubOnlineCounterInternal::kStashKind );
        if ( bKnownKind == false )
            SW_LOG_ERROR_ID( "HubOnlineCounter.UnknownKind", "Online counter '%#' has the unknown kind '%#' (Post or Stash)", getOwnerName().c_str(), _kind.c_str() );
    }

    void HubOnlineCounterComponent::onEndPlay()
    {
        _usedSubscription.reset();
        _screen = UIOwnedScreen{};
        Component::onEndPlay();
    }

    bool HubOnlineCounterComponent::isPost() const
    {
        return _kind == hashed_string( HubOnlineCounterInternal::kPostKind );
    }

    bool HubOnlineCounterComponent::openPanel()
    {
        UISubsystem* const            pUI      = game::findSubsystem<UISubsystem>();
        OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
        HubOnlineFlow* const          pFlow    = game::findSubsystem<HubOnlineFlow>();
        const bool                    bMissing = pUI == nullptr || pSession == nullptr || pFlow == nullptr;
        if ( bMissing )
            return false;
        requestRefresh( *pSession, *pFlow );
        // 화면은 `_screen` 이 쥐고 이 컴포넌트와 함께 닫히므로 this 를 그대로 붙인다.
        const RowPanelScreen::RowSource   source   = SW_DELEGATE_METHOD( RowPanelScreen::RowSource, &HubOnlineCounterComponent::buildRows, this );
        const RowPanelScreen::RowAction   action   = SW_DELEGATE_METHOD( RowPanelScreen::RowAction, &HubOnlineCounterComponent::handleRow, this );
        const RowPanelScreen::RowRevision revision = SW_DELEGATE_METHOD( RowPanelScreen::RowRevision, &HubOnlineCounterComponent::computeRevision, this );
        _screen                                    = UIOwnedScreen{};
        _screen                                    = UIOwnedScreen( *pUI, RowPanelScreen::open( *pUI, _panelDocument.path(), source, action, revision ) );
        return _screen.isHeld();
    }

    void HubOnlineCounterComponent::requestRefresh( OnlineSessionSubsystem& session, HubOnlineFlow& flow ) const
    {
        if ( HubOnlineCounterInternal::isLoggedIn( &session ) == false )
            return;
        if ( isPost() )
            flow.requestMailList( session );
        else
            flow.requestStash( session );
    }

    bool HubOnlineCounterComponent::pickRow( int32 row )
    {
        vector<PanelRow> listRow;
        buildRows( listRow );
        if ( VectorUtil::isValidIndex( listRow, row ) == false || listRow[static_cast<size_t>( row )]._verb == 0 )
            return false;
        handleRow( row );
        return true;
    }

    uint64 HubOnlineCounterComponent::computeRevision() const
    {
        const OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
        const HubOnlineFlow* const          pFlow    = game::findSubsystem<HubOnlineFlow>();
        const EconomyClient* const          pEconomy = pSession != nullptr ? pSession->find<EconomyClient>() : nullptr;
        uint64                              revision = pFlow != nullptr ? pFlow->computeReplyRevision() : 0;
        if ( pEconomy != nullptr )
            revision += pEconomy->getRevision();
        return revision + ( HubOnlineCounterInternal::isLoggedIn( pSession ) ? 1 : 0 );
    }

    void HubOnlineCounterComponent::handleUsed( const GameObject& /*user*/ )
    {
        if ( openPanel() == false )
            SW_LOG_WARNING_ID( "HubOnlineCounter.OpenRefused", "Online counter '%#' could not open - no online session", getOwnerName().c_str() );
    }

    void HubOnlineCounterComponent::addRow( string label, Verb verb, int32 argument )
    {
        _listRow.push_back( PanelRow{ std::move( label ), hashed_string{}, static_cast<int32>( verb ), argument } );
    }

    void HubOnlineCounterComponent::buildRows( vector<PanelRow>& outListRow )
    {
        _listRow.clear();
        _listShownParcel.clear();
        _listShownRecipient.clear();
        OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
        if ( HubOnlineCounterInternal::isLoggedIn( pSession ) == false )
            addRow( "Not logged in", Verb::None, 0 );
        else if ( isPost() )
            buildPostRows( *pSession );
        else
            buildStashRows( *pSession );
        outListRow = _listRow;
    }

    void HubOnlineCounterComponent::buildPostRows( OnlineSessionSubsystem& session )
    {
        addRow( "Refresh mail", Verb::Refresh, 0 );
        const MailboxClient* const pMailbox = session.find<MailboxClient>();
        if ( pMailbox == nullptr )
            return;
        for ( const MailView& mail : pMailbox->getMails() )
        {
            if ( mail._titleKey != MailboxProtocol::kParcelTitleKey || mail._state == ServiceMailState::Claimed )
                continue;
            const int32 parcel = static_cast<int32>( _listShownParcel.size() );
            _listShownParcel.push_back( mail );
            StringBuilder<constant::buffer::kMax256> line;
            line.appendFormat( "Claim parcel from %#", mail._senderName.c_str() );
            for ( const LedgerAssetAmount& attachment : mail._listAttachment )
            {
                line.appendFormat( "   %# %#", attachment._amount, attachment._assetID.getText().c_str() );
            }
            if ( mail._feeDue._amount > 0 )
                line.appendFormat( "   pay %#", mail._feeDue._amount );
            addRow( string( line.view() ), Verb::ClaimParcel, parcel );
            line.clear();
            line.appendFormat( "Return parcel to %#", mail._senderName.c_str() );
            addRow( string( line.view() ), Verb::ReturnParcel, parcel );
        }
        // 받는 이: 주소록(데이터) · 우편을 보낸 사람. 친구 목록의 접속 상태에는 표시 이름이 없다
        _listShownRecipient = _listRecipient;
        for ( const MailView& mail : pMailbox->getMails() )
        {
            if ( mail._titleKey == MailboxProtocol::kParcelTitleKey && VectorUtil::contains( _listShownRecipient, mail._senderName ) == false )
                _listShownRecipient.push_back( mail._senderName );
        }
        for ( int32 index = 0; index < static_cast<int32>( _listShownRecipient.size() ); ++index )
        {
            const string&                            name = _listShownRecipient[static_cast<size_t>( index )];
            StringBuilder<constant::buffer::kMax256> line;
            line.appendFormat( "Send %# to %#", _amount, name.c_str() );
            addRow( string( line.view() ), Verb::Send, index );
            line.clear();
            line.appendFormat( "Send %# to %#   collect on delivery", _amount, name.c_str() );
            addRow( string( line.view() ), Verb::SendCashOnDelivery, index );
        }
    }

    void HubOnlineCounterComponent::buildStashRows( OnlineSessionSubsystem& session )
    {
        const EconomyClient* const pEconomy = session.find<EconomyClient>();
        if ( pEconomy == nullptr )
            return;
        const string&                            currency = session.getGameSettings()._onlineSoftCurrency;
        StringBuilder<constant::buffer::kMax256> line;
        line.appendFormat( "Wallet %#   shared stash %#   slots %#", pEconomy->getBalance( currency ), pEconomy->getStashAmount( currency ), pEconomy->getStashSlotCount() );
        addRow( string( line.view() ), Verb::None, 0 );
        line.clear();
        line.appendFormat( "Put %# into the stash", _amount );
        addRow( string( line.view() ), Verb::StashAdd, 0 );
        line.clear();
        line.appendFormat( "Take %# from the stash", _amount );
        addRow( string( line.view() ), Verb::StashTake, 0 );
        addRow( "Expand the stash", Verb::StashExpand, 0 );
        addRow( "Refresh stash", Verb::Refresh, 0 );
    }

    void HubOnlineCounterComponent::handleRow( int32 row )
    {
        OnlineSessionSubsystem* const pSession = game::findSubsystem<OnlineSessionSubsystem>();
        HubOnlineFlow* const          pFlow    = game::findSubsystem<HubOnlineFlow>();
        const bool                    bUsable  = pFlow != nullptr && HubOnlineCounterInternal::isLoggedIn( pSession ) && VectorUtil::isValidIndex( _listRow, row );
        if ( bUsable == false )
            return;
        const PanelRow& pressed  = _listRow[static_cast<size_t>( row )];
        const size_t    argument = static_cast<size_t>( pressed._argument );
        switch ( static_cast<Verb>( pressed._verb ) )
        {
            case Verb::Refresh:
            {
                requestRefresh( *pSession, *pFlow );
                break;
            }
            case Verb::ClaimParcel:
            {
                pFlow->requestClaimParcel( *pSession, _listShownParcel[argument]._mailKey, _listShownParcel[argument]._kind );
                break;
            }
            case Verb::ReturnParcel:
            {
                pFlow->requestReturnParcel( *pSession, _listShownParcel[argument]._mailKey, _listShownParcel[argument]._kind );
                break;
            }
            case Verb::Send:
            {
                pFlow->requestSendParcel( *pSession, _listShownRecipient[argument], _amount, false );
                break;
            }
            case Verb::SendCashOnDelivery:
            {
                pFlow->requestSendParcel( *pSession, _listShownRecipient[argument], _amount, true );
                break;
            }
            case Verb::StashAdd:
            {
                pFlow->requestStashMove( *pSession, _amount, true );
                break;
            }
            case Verb::StashTake:
            {
                pFlow->requestStashMove( *pSession, _amount, false );
                break;
            }
            case Verb::StashExpand:
            {
                pFlow->requestStashExpand( *pSession );
                break;
            }
            case Verb::None:
            {
                break;
            }
        }
    }
} // namespace sw

#include "HubOnlineCounterComponent.cpp.gen.inl"
