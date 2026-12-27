/**
 * @file SRPGCursorComponent.h
 * @brief 택틱스 SRPG 키트의 클라이언트 쪽 — 입력 맵 액션으로 칸 커서를 옮기고 디렉터(`SRPGGameModeComponent`)에 명령을 내며, 전장을 프리팹 인스턴스로 보입니다.
 * @details 키트 세 갈래의 클라이언트 몫이다(`Game_Client_TacticsSRPG`, 전용 서버는 짓지 않는다). 디렉터의 명령(`confirmCell` · `endPlayerPhase`)과 읽기 API(`getField` 등)만 쓰고
 *          전장(규칙)을 직접 고치지 않는다. 디렉터는 같은 오브젝트에 먼저 붙인다 — 등록(`onRegister`)에서 찾아 핸들로 든다.
 *          명령과 그리기는 틱 뒤 게임 스레드에서 한다(디렉터 규칙도 틱 뒤에 돈다 — `GameModeComponent::kTickReadSafe`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Platform/Input/Map/GameInputView.h"
#include "Engine/World/Object/Prefab/PrefabAsset.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Client/View/PrefabViewPool.h"
#include "Game/Framework/Kits/Genre/Strategy/TacticsSRPG/Client/SRPGBattleHUDViewModel.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class GameObjectManager;
    class SRPGGameModeComponent;

    /**
     * @class SRPGCursorComponent
     * @brief `Move` 축을 한 번 기울일 때 커서를 한 칸 옮기고, 확정 액션은 커서 칸 확정(`confirmCell`), 차례 끝 액션은 아군 페이즈 끝(`endPlayerPhase`), 개발 액션은 고른 유닛 개발(`upgradeSelected`)로 디렉터에 넘깁니다.
     *        커서 밑 유닛의 위협 범위(`SRPGBattlefield::collectThreatCells`)를 위협 색으로 칠합니다.
     *        자동 전투 · 건너뛰기 · 배속 액션은 AI 가 도는 페이즈에도 받고, 화면 액션은 HUD 의 계통도 · 뽑기 화면을 차례로 열며 뽑기 액션은 뽑기 화면에서만 굴립니다(적지 않은 액션은 읽지 않는다).
     */
    REFLECT( Category = "TacticsSRPG", DisplayName = "SRPG Cursor", Tooltip = "Client side of a TacticsSRPG battle: moves the cell cursor from input, sends commands to the SRPG Game Mode on the same object and draws the field" )
    class SW_KIT_CLIENT_API SRPGCursorComponent : public GameModeViewComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        explicit SRPGCursorComponent( GameObject& owner );
        ~SRPGCursorComponent() override;

        void onBeginPlay() override;

        // ---- 자동화 감시 값이 읽는 것 ----
        FUNCTION( Watch = "SRPG.CursorX", Tooltip = "Cursor cell X" )
        int32 getCursorX() const { return _cursor._x; }
        FUNCTION( Watch = "SRPG.CursorY", Tooltip = "Cursor cell Y" )
        int32 getCursorY() const { return _cursor._y; }
        FUNCTION( Watch = "SRPG.ThreatCells", Tooltip = "Cells the unit under the cursor can strike (0 when the cursor is on no living unit)" )
        int32 getThreatCells() const { return static_cast<int32>( _listThreat.size() ); }
        FUNCTION( Watch = "SRPG.Screen", Tooltip = "HUD screen open over the field (0 none, 1 develop tree, 2 draw)" )
        int32 getScreen() const { return static_cast<int32>( _screen ); }

    protected:
        /** @brief 세운 모습을 지웁니다. */
        void destroyViews( GameObjectManager& manager ) override;

    private:
        /** @brief 틱 뒤 게임 스레드: 입력을 읽어 커서 · 명령을 내고 전장을 그립니다. */
        void updateCursor( GameObjectManager& manager, SRPGGameModeComponent& director );
        void submitInput( const GameModeInput& input, SRPGGameModeComponent& director );
        /** @brief `Move` 축을 한 번 기울일 때 커서를 한 칸 옮깁니다(놓았다가 다시 기울여야 다음 칸). */
        void moveCursor( const GameModeInput& input, const SRPGGameModeComponent& director );
        /** @brief 전장과 커서를 보입니다. 칸 (x, y) 는 절대 자리 (x, 0, y) 다. */
        void showField( const SRPGGameModeComponent& director, GameObjectManager& manager );
        /** @brief 팀 @p team 유닛의 색입니다. 제3세력은 양쪽 모두와 싸우므로 적과 다른 색이다(파이어 엠블렘 · 슈퍼로봇대전의 제3군 색). */
        FUNCTION( DevOnly )
        SRGBColor findUnitColor( int32 team, bool bSelected ) const;

    private:
        PROPERTY( Category = "Input", DisplayName = "Move Action", Tooltip = "InputMap 2D action that steps the cursor one cell per tilt (required)" )
        hashed_string _moveAction{ CommonInputActions::kMove };
        PROPERTY( Required, Category = "Input", DisplayName = "Confirm Action", Tooltip = "InputMap action that confirms the cursor cell: select, wait, move or attack (required)" )
        hashed_string _confirmAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "End Turn Action", Tooltip = "InputMap action that ends the player phase (required)" )
        hashed_string _endTurnAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Develop Action", Tooltip = "InputMap action that develops the selected unit into its first reachable branch (required)" )
        hashed_string _developAction{};
        PROPERTY( Required, Category = "Input", DisplayName = "Shove Action", Tooltip = "InputMap action that makes the selected unit shove the unit under the cursor (required)" )
        hashed_string _shoveAction{};
        PROPERTY( Category = "Input", DisplayName = "Auto Action", Tooltip = "InputMap action that toggles the auto battle (empty = the scene has no auto battle input)" )
        hashed_string _autoAction{};
        PROPERTY( Category = "Input", DisplayName = "Skip Action", Tooltip = "InputMap action that runs the rest of the AI phase at once (empty = none)" )
        hashed_string _skipAction{};
        PROPERTY( Category = "Input", DisplayName = "Pause Action", Tooltip = "InputMap action that pauses the AI step pacing; the three speed actions are read only when all are written" )
        hashed_string _pauseAction{};
        PROPERTY( Category = "Input", DisplayName = "Faster Action", Tooltip = "InputMap action that speeds the AI step pacing up one step" )
        hashed_string _fasterAction{};
        PROPERTY( Category = "Input", DisplayName = "Slower Action", Tooltip = "InputMap action that slows the AI step pacing down one step" )
        hashed_string _slowerAction{};
        PROPERTY( Category = "Input", DisplayName = "Screen Action", Tooltip = "InputMap action that steps the HUD screen: none, develop tree, draw (empty = the scene has no HUD screens)" )
        hashed_string _screenAction{};
        PROPERTY( Category = "Input", DisplayName = "Draw Action", Tooltip = "InputMap action that rolls one draw with campaign funds while the draw screen is open (empty = none)" )
        hashed_string _drawAction{};
        PROPERTY( Category = "View", DisplayName = "Cube Prefab", Required, Tooltip = "1 m cube stretched into the cells and the cursor" )
        AssetRef<PrefabAsset> _cubePrefab;
        PROPERTY( Category = "View", DisplayName = "Sphere Prefab", Required, Tooltip = "1 m diameter sphere scaled to a unit" )
        AssetRef<PrefabAsset> _spherePrefab;
        PROPERTY( Category = "View", DisplayName = "Tile Half Extent", Tooltip = "Half size of one drawn cell; its top is the floor", Units = m )
        float3 _tileHalfExtent{ 0.48f, 0.05f, 0.48f };
        PROPERTY( Required, Category = "View", DisplayName = "Tile Color" )
        SRGBColor _tileColor{};
        PROPERTY( Category = "View", DisplayName = "Unit Radius", Min = 0.01, Units = m )
        float32 _unitRadius{ 0.35f };
        PROPERTY( Category = "View", DisplayName = "Unit Height", Tooltip = "Height of a unit's center above the floor", Units = m )
        float32 _unitHeight{ 0.4f };
        PROPERTY( Required, Category = "View", DisplayName = "Player Color" )
        SRGBColor _playerColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Selected Color" )
        SRGBColor _selectedColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Enemy Color" )
        SRGBColor _enemyColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Third Color", Tooltip = "Tint of third-faction units, which fight both the player and the enemy" )
        SRGBColor _thirdColor{};
        PROPERTY( Category = "View", DisplayName = "Cursor Half Extent", Units = m )
        float3 _cursorHalfExtent{ 0.5f, 0.02f, 0.5f };
        PROPERTY( Category = "View", DisplayName = "Cursor Height", Units = m )
        float32 _cursorHeight{ 0.05f };
        PROPERTY( Required, Category = "View", DisplayName = "Cursor Color" )
        SRGBColor _cursorColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Threat Color", Tooltip = "Tint of the cells the unit under the cursor can strike (its threat range)" )
        SRGBColor _threatColor{};
        PROPERTY( Required, Category = "View", DisplayName = "Burning Color", Tooltip = "Tint of the cells that are on fire" )
        SRGBColor _burningColor{};
        PROPERTY( Category = "View", DisplayName = "Height Step", Tooltip = "Drawn height of one terrain height level", Units = m, Min = 0.0 )
        float32 _heightStep{ 0.4f };

        PROPERTY( Transient )
        PrefabViewPool _cubeViews;
        PROPERTY( Transient )
        PrefabViewPool _unitViews;
        PROPERTY( Transient )
        int2 _cursor;
        PROPERTY( Transient )
        vector<int2> _listThreat; ///< 커서 밑 유닛의 위협 범위(전장 개정 · 커서 밑 유닛이 바뀔 때만 `showField` 가 다시 모은다)
        PROPERTY( Transient )
        vector<uint8> _listThreatMark; ///< 칸마다 위협 범위 안인지(`_listThreat` 와 함께 다시 칠한다)
        PROPERTY( Transient )
        optional<int32> _threatUnit; ///<`_listThreat` 를 모은 유닛
        PROPERTY( Transient )
        uint32 _threatRevision{ 0 }; ///< `_listThreat` 를 모은 때의 `SRPGBattlefield::getRevision`
        PROPERTY( Transient, ReadOnly, Watch = "SRPG.DevelopBranches", Tooltip = "Develop branches the develop tree screen lists for the shown unit" )
        int32 _developBranchCount{ 0 };
        PROPERTY( Transient )
        unique_ptr<SRPGBattleHUDViewModel> _hudViewModel; ///< HUD 가 보는 값. HUD 가 없는 씬은 보일 곳 없이 값만 든다
        PROPERTY( Transient )
        SRPGBattleHUDScreen _screen{ SRPGBattleHUDScreen::None }; ///< 열린 HUD 화면(화면 액션이 넘긴다)
        PROPERTY( Transient )
        AxisStepEdge _cursorEdgeX; ///< 놓아야 다음 칸을 옮긴다
        PROPERTY( Transient )
        AxisStepEdge _cursorEdgeY;
        PROPERTY( Transient )
        uint8 _bCursorPlaced : 1; ///< 판이 열린 뒤 커서를 첫 아군 칸에 놓았다
        PROPERTY( Transient )
        uint8                  _bThreatFresh : 1; ///< `_listThreat` 가 `_threatUnit` · `_threatRevision` 의 결과다(판이 열리면 꺼진다)
        [[maybe_unused]] uint8 _reserved     : 6;
    };
} // namespace sw
