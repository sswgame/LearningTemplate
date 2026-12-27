#include "pch.h"

#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/Client/SRPGCursorComponent.h"

#include "Core/Math/MathUtil.h"

#include "Engine/Base/WorldOrigin.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/World/Object/GameObject/GameObject.h"
#include "Engine/World/Object/GameObject/GameObjectManager.h"

#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/Component/SRPGGameModeComponent.h"
#include "Game/Framework/Runtime/Base/Subsystem/GameSubsystems.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"

namespace sw
{
    namespace
    {
        struct SRPGCursorComponentInternal
        {
            /** @brief 축이 이보다 기울어야 커서를 한 칸 옮긴다(스틱 떨림을 칸 이동으로 읽지 않게). */
            static constexpr float32 kCursorThreshold = 0.5f;
        };
    } // namespace

    SRPGCursorComponent::SRPGCursorComponent( GameObject& owner )
        : GameModeViewComponent( owner, GameModeViewBinding::of<&SRPGCursorComponent::updateCursor, &SRPGCursorComponent::submitInput>() )
        , _cubeViews{}
        , _unitViews{}
        , _cursor{}
        , _listThreat{}
        , _hudViewModel{}
        , _cursorEdgeX{}
        , _cursorEdgeY{}
        , _bCursorPlaced{ SW_FALSE }
        , _bThreatFresh{ SW_FALSE }
        , _reserved{ 0 }
    {
    }

    SRPGCursorComponent::~SRPGCursorComponent() = default;

    void SRPGCursorComponent::onBeginPlay()
    {
        GameModeViewComponent::onBeginPlay();
        _bCursorPlaced = SW_FALSE;
        _bThreatFresh  = SW_FALSE; // 새 판의 전장은 개정 번호가 처음부터 다시 센다
        _screen        = SRPGBattleHUDScreen::None;
        _cursorEdgeX.reset();
        _cursorEdgeY.reset();
    }

    void SRPGCursorComponent::destroyViews( GameObjectManager& manager )
    {
        _cubeViews.destroyAll( manager );
        _unitViews.destroyAll( manager );
        _hudViewModel.reset();
    }

    void SRPGCursorComponent::moveCursor( const GameModeInput& input, const SRPGGameModeComponent& director )
    {
        const float2  axis      = input.getVector2D( _moveAction );
        const float32 threshold = SRPGCursorComponentInternal::kCursorThreshold;
        const int2    fresh{ _cursorEdgeX.consume( axis._x, threshold ), _cursorEdgeY.consume( axis._y, threshold ) };
        const int2    moved{ _cursor._x + fresh._x, _cursor._y + fresh._y };
        if ( director.getField().isInside( moved ) )
            _cursor = moved;
    }

    void SRPGCursorComponent::updateCursor( GameObjectManager& manager, SRPGGameModeComponent& director )
    {
        if ( _bCursorPlaced == SW_FALSE )
        {
            // 첫 아군 유닛 칸에서 시작한다(디렉터는 아군을 먼저 놓는다).
            for ( const SRPGUnit& unit : director.getField().getUnits() )
            {
                if ( unit._team == kSRPGPlayerTeam )
                {
                    _cursor = unit._cell;
                    break;
                }
            }
            _bCursorPlaced = SW_TRUE;
        }
        dispatchInput( manager, director );
        drawFrame( std::tie( _cubeViews, _unitViews ), manager, &SRPGCursorComponent::showField, director, manager );
        _developBranchCount = ensureHUDViewModel( _hudViewModel ).show( director, _cursor, _screen );
    }

    void SRPGCursorComponent::submitInput( const GameModeInput& input, SRPGGameModeComponent& director )
    {
        // 자동 전투 · 건너뛰기 · 배속은 AI 가 도는 페이즈에도 받는다. 액션을 적지 않은 씬은 그 입력이 없다.
        if ( _autoAction.empty() == false && input.wasActionTriggered( _autoAction ) )
            (void)director.toggleAutoBattle();
        if ( _skipAction.empty() == false && input.wasActionTriggered( _skipAction ) )
            (void)director.skipAIPhase();
        const bool bSpeedActions = _pauseAction.empty() == false && _fasterAction.empty() == false && _slowerAction.empty() == false;
        if ( bSpeedActions )
            input.submitSpeedActions( director, _pauseAction, _fasterAction, _slowerAction );
        // 화면(계통도 · 뽑기)은 보기만 하므로 언제든 넘긴다.
        if ( _screenAction.empty() == false && input.wasActionTriggered( _screenAction ) )
            _screen = static_cast<SRPGBattleHUDScreen>( ( static_cast<uint8>( _screen ) + 1 ) % static_cast<uint8>( SRPGBattleHUDScreen::Count ) );
        // 커서와 유닛 명령은 사람이 모는 아군 페이즈에만 받는다.
        if ( director.isAwaitingCommand() == false )
            return;
        const bool bDrawOpen = _screen == SRPGBattleHUDScreen::Draw && _drawAction.empty() == false;
        if ( bDrawOpen && input.wasActionTriggered( _drawAction ) )
            (void)director.drawUnit();
        moveCursor( input, director );
        // 할 수 없는 칸 · 페이즈 밖 명령은 디렉터가 거절하고 까닭을 남긴다 — 커서는 결과로 바뀌지 않는다.
        if ( input.wasActionTriggered( _confirmAction ) )
            (void)director.confirmCell( _cursor );
        if ( input.wasActionTriggered( _endTurnAction ) )
            (void)director.endPlayerPhase();
        if ( input.wasActionTriggered( _developAction ) )
            (void)director.upgradeSelected();
        if ( input.wasActionTriggered( _shoveAction ) )
            (void)director.shoveCell( _cursor );
    }

    void SRPGCursorComponent::showField( const SRPGGameModeComponent& director, GameObjectManager& manager )
    {
        const SRPGBattlefield& field = director.getField();
        // 칸 (x, y) 를 절대 자리 (x, 0, y) 에 둔다 — 위에서 내려다본다.
        const float3 tileScale = _tileHalfExtent * 2.0f;
        // 커서 밑 유닛의 위협 범위(빨간 칸)다. 살아 있는 유닛이 아니면 비어 있다.
        // 위협 범위는 전장이 바뀌거나 커서가 다른 유닛 위로 갈 때만 다시 구한다(이동 범위 탐색 + 무기 사거리라 프레임마다 돌리기엔 비싸다).
        const optional<int32> cursorUnit   = field.findUnitAt( _cursor );
        const bool            bThreatStale = _bThreatFresh == SW_FALSE || _threatUnit != cursorUnit || _threatRevision != field.getRevision();
        if ( bThreatStale )
        {
            _listThreat.clear();
            if ( cursorUnit.has_value() )
                field.collectThreatCells( *cursorUnit, _listThreat );
            // 칸마다 위협 목록을 훑으면 칸 수 x 위협 수다 - 표를 한 번 칠하고 칸당 한 번 읽는다.
            _listThreatMark.assign( MathUtil::multiplySize( field.getWidth(), field.getHeight() ), SW_FALSE );
            for ( const int2& threatCell : _listThreat )
            {
                if ( field.isInside( threatCell ) )
                    _listThreatMark[MathUtil::multiplySize( threatCell._y, field.getWidth() ) + static_cast<size_t>( threatCell._x )] = SW_TRUE;
            }
            _threatUnit     = cursorUnit;
            _threatRevision = field.getRevision();
            _bThreatFresh   = SW_TRUE;
        }
        const int32 width = field.getWidth();
        for ( int32 y = 0; y < field.getHeight(); ++y )
        {
            for ( int32 x = 0; x < width; ++x )
            {
                const bool      bThreat = _listThreatMark[MathUtil::multiplySize( y, width ) + static_cast<size_t>( x )] != SW_FALSE;
                const SRGBColor color   = field.isBurning( int2{ x, y } ) ? _burningColor : ( bThreat ? _threatColor : _tileColor );
                const float32   lift    = static_cast<float32>( field.computeHeight( int2{ x, y } ) ) * _heightStep;
                (void)_cubeViews.show( manager, _cubePrefab, AbsolutePosition{ float3( static_cast<float32>( x ), lift - _tileHalfExtent._y, static_cast<float32>( y ) ) }, tileScale, 0.0f, color );
            }
        }
        const float32 cursorLift = static_cast<float32>( field.computeHeight( _cursor ) ) * _heightStep;
        (void)_cubeViews.show( manager, _cubePrefab, AbsolutePosition{ float3( static_cast<float32>( _cursor._x ), cursorLift + _cursorHeight, static_cast<float32>( _cursor._y ) ) }, _cursorHalfExtent * 2.0f, 0.0f,
                               _cursorColor );

        const float3 unitScale{ _unitRadius * 2.0f };
        for ( size_t index = 0; index < field.getUnits().size(); ++index )
        {
            const SRPGUnit& unit = field.getUnits()[index];
            if ( unit._bAlive == SW_FALSE )
                continue;
            const SRGBColor color    = findUnitColor( unit._team, static_cast<int32>( index ) == director.getSelectedUnit() );
            const float32   unitLift = static_cast<float32>( field.computeHeight( unit._cell ) ) * _heightStep;
            (void)_unitViews.show( manager, _spherePrefab, AbsolutePosition{ float3( static_cast<float32>( unit._cell._x ), unitLift + _unitHeight, static_cast<float32>( unit._cell._y ) ) }, unitScale, 0.0f, color );
        }
    }

    SRGBColor SRPGCursorComponent::findUnitColor( int32 team, bool bSelected ) const
    {
        if ( team == kSRPGPlayerTeam )
            return bSelected ? _selectedColor : _playerColor;
        return team == kSRPGThirdTeam ? _thirdColor : _enemyColor;
    }
} // namespace sw
