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
        if ( io.isReading() && io.isOk() )
            ++_fieldRevision;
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
            pWallet->getWallet().add( _pCropCatalog->getCurrency(), _startingGold );
        _field.emplace( _fieldWidth, _fieldHeight, *_pCropCatalog );
        // 같은 판의 공유 땅이 있으면 밭 칸을 거기서 차지한다(마을 · 집 부지가 같은 땅을 나눈다). 복원한 판은 땅 상태가 같은 칸을 이미 이 키트의 것으로 싣는다.
        LandRegistry& land = pState->getLand();
        if ( land.isInitialized() && _field->claimLand( land, _landCell ) == false )
        {
            SW_LOG_ERROR_ID( "FarmPlot.LandTaken", "[FarmPlot] the field at land cell (%#, %#) overlaps land another kit owns or lies outside the land - the field cannot start", _landCell._x, _landCell._y );
            _field.reset();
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
        if ( pWallet != nullptr && _pCropCatalog.get() != nullptr ) // 밭이 열리지 못한 판은 카탈로그가 없다
            MinigameResultValue::addMoney( outListValue, pWallet->getWallet().getBalance( _pCropCatalog->getCurrency() ) - _startingGold );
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
        harvest.setCurrency( _pCropCatalog->getCurrency() );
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
                            wallet.getWallet().getBalance( _pCropCatalog->getCurrency() ) );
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
