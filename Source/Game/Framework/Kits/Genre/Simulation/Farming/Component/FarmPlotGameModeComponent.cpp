#include "pch.h"

#include "Game/Framework/Kits/Genre/Simulation/Farming/Component/FarmPlotGameModeComponent.h"

#include "Engine/Asset/Cache/SharedAssetCache.h"
#include "Engine/Object/GameObject/GameObject.h"
#include "Engine/Serialization/Serializer/Archive.h"
#include "Engine/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Runtime/Base/Minigame/MinigameStack.h"
#include "Game/Framework/Runtime/Gameplay/GameState/PlayerComponentUtil.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/WalletComponent.h"

namespace sw
{
    FarmPlotGameModeComponent::FarmPlotGameModeComponent()
        : _pCropCatalog{}
        , _field{}
        , _speed{}
        , _fieldRevision{ 0 }
        , _bFastForward{ SW_FALSE }
        , _reserved{ 0 }
        , _minigameResultPort{}
    {
    }

    FarmPlotGameModeComponent::~FarmPlotGameModeComponent() = default;

    void FarmPlotGameModeComponent::serializeGameState( StateIO& io )
    {
        io.header( kStateFormat );
        if ( io.isOk() == false )
            return;
        if ( _field.has_value() == false )
        {
            SW_LOG_ERROR_ID( "FarmPlot.StateNeedsField", "[FarmPlot] 판이 열리기 전에는 상태를 읽고 쓰지 않는다" );
            io.fail();
            return;
        }
        FarmField::serializeSection( io, _field, _fieldWidth, _fieldHeight, *_pCropCatalog );
        io.end();
        if ( io.isReading() == false || io.isOk() == false )
            return;
        // 읽은 밭은 새로 지은 값이라 땅 묶음이 없다 — 땅 쪽의 칠한 셀은 그대로이니 같은 자리를 다시 묶는다.
        GameStateComponent* const pState = GameStateComponent::findOnOwner( *this );
        if ( io.check( pState != nullptr && claimSharedLand( *pState ) ) == false )
            return;
        ++_fieldRevision;
    }

    bool FarmPlotGameModeComponent::claimSharedLand( GameStateComponent& state )
    {
        if ( state.getLand().isInitialized() == false )
            return true; // 땅이 없는 씬은 밭이 단독으로 돈다(선택 연동이다)
        if ( requireField().claimLand( state.getLand(), _landOrigin ) )
            return true;
        SW_LOG_ERROR_ID( "FarmPlot.LandTaken", "[FarmPlot] the shared land at (%#, %#) is taken by another kit or lies outside the land - the field cannot start", _landOrigin._x, _landOrigin._y );
        return false;
    }

    bool FarmPlotGameModeComponent::startGame()
    {
        _field.reset(); // 시작이 실패하면 밭이 없는 채로 둔다
        if ( acquireRequired( _cropDataPath, _pCropCatalog ) == false || _speed.initialize( _speedRange ) == false )
            return false; // 까닭은 남았다
        if ( _pCropCatalog->findCrop( _crop.key() ) == nullptr )
        {
            SW_LOG_ERROR_ID( "FarmPlot.CropUnknown", "[FarmPlot] the field cannot start - crop '%#' is not in the crop catalog", _crop.c_str() );
            return false;
        }
        if ( _harvestedFlag.isValid() == false )
        {
            SW_LOG_ERROR_ID( "FarmPlot.NoHarvestedFlag", "[FarmPlot] the field cannot start - the harvested flag is not named" );
            return false;
        }
        if ( _stateSettings._clock._listSeason.empty() ) // 빈 목록은 계절 하나("Default")라 작물 계절과 맞지 않아 아무것도 자라지 않는다
        {
            SW_LOG_ERROR_ID( "FarmPlot.NoSeasons", "[FarmPlot] 디렉터의 State Settings 시계에 계절이 없어 밭을 열지 않는다" );
            return false;
        }
        // 이 오브젝트의 첫 디렉터가 판을 연다. 시작 돈은 새 판일 때만(복원한 판 위에 덧쌓이지 않게).
        GameStateComponent* pState = GameStateComponent::openOnOwner( *this, _stateSettings );
        if ( pState == nullptr )
            return false;
        const GameObject* const pPlayerState = requirePlayerState();
        WalletComponent* const  pWallet      = pPlayerState != nullptr ? PlayerComponentUtil::requireOn<WalletComponent>( *pPlayerState ) : nullptr;
        if ( pWallet == nullptr )
            return false; // 까닭은 찾기가 남겼다
        if ( pWallet->isFreshGame() )
            pWallet->getWallet().add( Wallet::getDefaultCurrency(), _startingGold );
        _field.emplace( _fieldWidth, _fieldHeight, *_pCropCatalog );
        if ( claimSharedLand( *pState ) == false )
        {
            _field.reset(); // 땅을 못 얻은 밭은 열지 않는다
            return false;
        }
        const hashed_string season = pState->getClock().getSeasonName();
        for ( int32 y = 0; y < _fieldHeight; ++y )
        {
            for ( int32 x = 0; x < _fieldWidth; ++x )
            {
                replant( x, y, season );
            }
        }
        _bFastForward = SW_FALSE;
        ++_fieldRevision;
        return true;
    }

    void FarmPlotGameModeComponent::onGameStarted()
    {
        SW_LOG_INFO_ID( "FarmPlot.Open", "[FarmPlot] the field is open - hold fast forward to speed up the clock" );
    }

    bool FarmPlotGameModeComponent::submitFastForward( bool bHeld )
    {
        if ( isStarted() == false )
            return false;
        _bFastForward = bHeld ? SW_TRUE : SW_FALSE;
        return true;
    }

    void FarmPlotGameModeComponent::MinigameResultPort::collectMinigameResult( vector<MinigameResultValue>& outListValue ) const
    {
        getPortOwner<const FarmPlotGameModeComponent>( *this, offsetof( FarmPlotGameModeComponent, _minigameResultPort ) ).collectMinigameResult( outListValue );
    }

    void FarmPlotGameModeComponent::collectMinigameResult( vector<MinigameResultValue>& outListValue ) const
    {
        const GameObject* const      pPlayerState = findPlayerState();
        const WalletComponent* const pWallet      = pPlayerState != nullptr ? pPlayerState->getComponent<WalletComponent>() : nullptr;
        if ( pWallet != nullptr )
            MinigameResultValue::addMoney( outListValue, pWallet->getWallet().getBalance( Wallet::getDefaultCurrency() ) - _startingGold );
    }

    void FarmPlotGameModeComponent::updateGame( GameSeconds frameTime )
    {
        (void)frameTime;
        GameStateComponent* pState  = GameStateComponent::findOnOwner( *this );
        WalletComponent*    pWallet = findOnPlayerState<WalletComponent>();
        if ( pState == nullptr || pWallet == nullptr )
            return;
        // 시계를 미는 것은 이 디렉터 하나다(뒤에 붙은 디렉터는 읽기만).
        const bool bFastForward = isAutoPlayOn() || _bFastForward == SW_TRUE;
        if ( _speed.setTimeScale( bFastForward ? _fastTimeScale : 1.0f ) == false || pState->getClock().setTimeScale( _speed.getTimeScale() ) == false )
            return; // 배속은 디렉터의 GameSpeedControl 이 쥐고 공유 시계가 받는다(감사 K-10)
        for ( const WorldClockEvent& clockEvent : pState->getClockEvents() )
        {
            if ( clockEvent._kind == WorldClockEvent::Kind::DayChanged )
                startNextDay( *pState, *pWallet );
        }
    }

    void FarmPlotGameModeComponent::startNextDay( GameStateComponent& state, WalletComponent& wallet )
    {
        const hashed_string season = state.getClock().getSeasonName(); // 계절은 공유 시계의 데이터
        FarmField&          field  = requireField();
        field.advanceDay( season, false );
        FarmShippingBin harvest; // 거둔 것은 출하함과 같은 정산(64 비트 합, 카탈로그 가격)으로 판다
        for ( int32 y = 0; y < _fieldHeight; ++y )
        {
            for ( int32 x = 0; x < _fieldWidth; ++x )
            {
                const FarmTile* pTile = field.findTile( x, y );
                if ( pTile == nullptr || pTile->_bReady == SW_FALSE )
                {
                    (void)field.water( x, y );
                    continue;
                }
                hashed_string produce;
                int32         count           = 0;
                const bool    bHarvestedCrops = field.harvest( x, y, produce, count ) == FarmActionResult::Done && 0 < count;
                if ( bHarvestedCrops )
                {
                    harvest.addItem( produce, count );
                    (void)state.getFlags().addFlag( _harvestedFlag, count );
                }
                replant( x, y, season );
            }
        }
        const int64 earned = harvest.settleShipping( *_pCropCatalog, wallet.getWallet() );
        if ( 0 < earned )
        {
            SW_LOG_INFO_ID( "FarmPlot.DayHarvestSold", "[FarmPlot] day %# - harvest sold for %# G (wallet %# G)", state.getClock().getDay(), earned,
                            wallet.getWallet().getBalance( Wallet::getDefaultCurrency() ) );
        }
        ++_fieldRevision;
    }

    void FarmPlotGameModeComponent::replant( int32 x, int32 y, const hashed_string& season )
    {
        FarmField& field = requireField();
        (void)field.till( x, y );
        (void)field.water( x, y );
        const CropDef* const pCrop = _pCropCatalog->findCrop( _crop.key() ); // 판을 열 때 보았다 — 다시 읽은 카탈로그가 지웠으면 심지 않는다
        if ( pCrop != nullptr )
            (void)field.plant( x, y, pCrop->_seedItem, season );
    }
} // namespace sw
