/**
 * @file RTSCommandInputComponent.h
 * @brief RTS 키트의 클라이언트 쪽 입력 — 이 화면의 사람이 유닛을 고르고(끌기 · 클릭 · 부대) 명령 · 생산 · 건설 · 속도 입력을 디렉터(`SkirmishGameModeComponent`)의 명령으로 넘기며, 판 알림을 소리 · 로그로 냅니다.
 * @details 키트 세 갈래의 클라이언트 몫이다(`Game_Client_RealTimeStrategy`, 전용 서버는 짓지 않는다). 디렉터의 명령(`submitCommand` · `submitTimeInput`)과 읽기 API 만 쓰고 월드(규칙)를 직접 고치지 않는다.
 *          디렉터는 같은 오브젝트에 먼저 붙인다 — 등록(`onRegister`)에서 찾아 핸들로 든다. 언리얼의 PlayerController(선택 · 명령) 자리다.
 *          명령은 틱 뒤 게임 스레드에서 낸다. 이 컴포넌트는 `PostUpdate` 라 디렉터 걸음 뒤에 돌아, 넘긴 명령은 다음 걸음이 쓴다.
 *
 *          저장 계약: 고른 유닛 · 부대는 이 화면 사람의 것이라 판 상태(디렉터)가 아니라 이 컴포넌트의 구간이다 — 세이브 · 핫 리로드는 넘기고(스타크래프트 II 의 세이브가 부대 지정을 지키는 것과 같다),
 *          락스텝 체크섬과 전용 서버의 판 상태에는 없다. 유닛 id 는 그 판의 것이라 판의 정체(`SkirmishGameModeComponent::getMatchID`)를 함께 싣고, 열린 판의 정체와 다르면(세이브 판이 맞지 않아 새로 연 판 · 다시 연 판) 버린다. 죽은 id 는 다음 프레임이 걸러 낸다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/FormatDesc.h"
#include "Engine/Data/Serialization/Reference/CatalogKey.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"

#include "Game/Framework/Client/View/GameModeViewComponent.h"
#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSCatalog.h"
#include "Game/Framework/Kits/Genre/Strategy/RealTimeStrategy/RTSSimulation.h"
#include "Game/Framework/Kits/Genre/Strategy/StrategyBase/Client/IGroundBoxSource.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    enum class SelectionMode : uint8; // Engine/Platform/Input/RawInputEvent.h, 값으로만 넘겨 헤더를 끌어오지 않는다

    /**
     * @class RTSSelection
     * @brief 이 화면의 플레이어가 선택한 유닛과 부대를 관리합니다. 화면 좌표를 월드 위치로 바꾸는 일은 쓰는 쪽(`RTSCommandInputComponent`)이 합니다.
     * @details 끌어서 선택은 스타크래프트 규칙을 따른다. 사각형 안에 내 움직이는 유닛이 있으면 그것만 고르고, 없으면 내 건물 하나, 그것도 없으면 보이는 남의 유닛 하나를 고른다.
     *          남의 것을 고르면 명령을 줄 수 없다(`isCommandable`). 죽은 유닛은 `prune` 이 선택에서 뺀다.
     */
    class SW_KIT_CLIENT_API RTSSelection
    {
    public:
        static constexpr int32 kGroupCount = 10;

        RTSSelection();

        /** @brief 한 번에 고를 수 있는 최대 수를 정합니다. 0 이면 제한이 없고, 스타크래프트 1 은 12 입니다. */
        void setMaxCount( int32 maxCount ) { _maxCount = maxCount; }
        void setPlayer( int32 player ) { _player = player; }

        /** @brief XZ 평면의 사각형(두 모서리) 안을 고릅니다. @p mode 가 `Replace` 가 아니면 지금 고른 것에 더합니다(쉬프트, 사각형은 빼지 않는다). */
        void selectInRect( const RTSSimulation& world, const float3& cornerA, const float3& cornerB, SelectionMode mode );
        /** @brief 유닛 하나를 고릅니다. `Toggle` 은 이미 골랐으면 빼고 아니면 더한다. 넣고 빼기는 내 움직이는 유닛끼리만이고, 그 밖이면 `Replace` 처럼 그 유닛만 고른다. */
        void selectUnit( const RTSSimulation& world, RTSUnitID unitID, SelectionMode mode );
        /** @brief 사각형 안에서 @p unitID 와 같은 종류인 내 유닛을 고릅니다(Ctrl + 클릭, 스타크래프트 2 의 같은 종류 고르기). */
        void selectSameType( const RTSSimulation& world, RTSUnitID unitID, const float3& cornerA, const float3& cornerB );
        void clear() { _listSelected.clear(); }

        /** @brief 지금 고른 것을 부대로 지정합니다(Ctrl + 숫자). */
        void assignGroup( int32 group );
        /** @brief 지금 고른 것을 부대에 추가합니다(Shift + 숫자). */
        void addToGroup( int32 group );
        /** @brief 부대를 선택합니다(숫자). 부대가 비었으면 false 를 반환합니다. */
        bool recallGroup( const RTSSimulation& world, int32 group );

        /** @brief 죽은 유닛을 선택과 부대에서 뺍니다. */
        void prune( const RTSSimulation& world );

        const vector<RTSUnitID>& getSelected() const { return _listSelected; }
        const vector<RTSUnitID>& getGroup( int32 group ) const;
        /** @brief 가장 먼저 고른 유닛을 반환합니다(명령 카드와 초상화에 씁니다). */
        RTSUnitID getPrimary() const { return _listSelected.empty() ? RTSUnitID{} : _listSelected.front(); }
        bool      isSelected( RTSUnitID unitID ) const;
        /** @brief 고른 것이 모두 내 것이라 명령을 줄 수 있는지 반환합니다. */
        bool isCommandable( const RTSSimulation& world ) const;

        /**
         * @brief 고른 유닛과 부대를 유닛 id(세대 포함)로 씁니다. 핫 리로드와 세이브에 쓰며, 같은 id 를 복원한 월드와 함께 읽어야 합니다.
         *        `writeState` 가 쓴 바이트를 읽어 상태를 복원합니다. 데이터가 깨졌으면 false 를 반환하고 상태는 그대로입니다. 죽은 유닛은 다음 `prune` 이 걸러 냅니다.
         */
        SW_DECLARE_STATE_IO();

    private:
        void addUnit( RTSUnitID unitID );

    private:
        vector<RTSUnitID> _listSelected;
        vector<RTSUnitID> _arrGroup[kGroupCount];
        int32             _player;
        int32             _maxCount;
    };

    class CameraDirectorComponent;
    struct CameraPresetDef;
    class GameModeInput;
    class GameObjectManager;
    class SkirmishGameModeComponent;

    /**
     * @struct RTSBuildShortcut
     * @brief 건설 단축키 하나입니다 — 누르는 액션과 그 액션이 짓는 건물이 한 줄이다(목록의 차례를 바꿔도 짝이 바뀌지 않는다).
     */
    REFLECT()
    struct RTSBuildShortcut
    {
        REFLECT_BODY();
        PROPERTY( Required, DisplayName = "Action", Tooltip = "Input action that places the building" )
        hashed_string _action{};
        PROPERTY( Required, DisplayName = "Unit", Tooltip = "Unit catalog id of the building the action places" )
        CatalogKey<RTSUnitDef> _unitID{};
    };

    /**
     * @class RTSCommandInputComponent
     * @brief 이 화면의 고르기와 명령 입력입니다. 구경(모두 컴퓨터)이면 카메라 이동 · 속도 · 현황만 받습니다.
     */
    REFLECT( Category = "RealTimeStrategy", DisplayName = "RTS Command Input",
             Tooltip = "Client side of a skirmish: selects units and sends orders, training, building and speed input to the Skirmish Game Mode on the same object" )
    class SW_KIT_CLIENT_API RTSCommandInputComponent : public GameModeViewComponent
    {
    public:
        REFLECT_BODY();

        static constexpr TickGroup kTickGroup = TickGroup::PostUpdate;

        /** @brief 고르기 · 끌기는 틱 뒤 게임 스레드에서만 바뀝니다 — 유닛 뷰 · 끌기 상자가 병렬 틱에서 읽어도 됩니다. */
        static constexpr bool kTickReadSafe = true;
        /** @brief 고른 유닛 · 부대를 코덱 상태 바이트로만 싣습니다(`io.reflected`) — 스냅숏 · 핫 리로드가 이 코덱으로 되돌린다. */
        static constexpr bool kStateBytesRoot = true;

        explicit RTSCommandInputComponent( GameObject& owner );
        ~RTSCommandInputComponent() override;

        /** @brief 고른 유닛 · 부대를 씁니다(`ComponentStateCodec::captureObject`). 읽기가 끝까지 맞지 않으면 읽기 전 바이트로 되돌립니다. */
        SW_DECLARE_STATE_IO( StateReadMode::OrRevert );
        /** @brief 복원했으면 읽기 전 고르기에 걸린 끌기 · 공격 이동 대기를 버립니다(판이 바뀔 때 `applyMatch` 가 끌기를 버리는 것과 같다). */
        void onStateApplied( bool bRestored ) override;

        // ---- 뷰 · 감시 값이 읽는 것 ----
        bool isSelected( RTSUnitID unitID ) const { return _selection.isSelected( unitID ); }
        /** @brief 끌어서 선택하는 중이면 true 이고 끈 사각형의 중심과 크기를 채웁니다(`IGroundBoxSource`). */
        [[nodiscard]] bool tryGetGroundBox( float2& outCenter, float2& outSize ) const;
        FUNCTION( Watch = "Skirmish.SelectedCount", Tooltip = "Units in the human selection" )
        uint32 getSelectedCount() const { return static_cast<uint32>( _selection.getSelected().size() ); }
        /** @brief 고른 유닛 가운데 앞 명령이 이동인 수입니다. 같은 오브젝트에 디렉터가 없으면 값이 없다. */
        FUNCTION( Watch = "Skirmish.SelectedMovingCount", Tooltip = "Selected units whose current order is a move" )
        optional<int32> countSelectedMoving() const;
        /** @brief 고른 유닛들의 지금 명령 목표 가운데 가장 먼 둘의 거리입니다. 대형이면 자리가 갈라져 0 보다 크고, 아니면 모두 같은 점이라 0 입니다. */
        FUNCTION( Watch = "Skirmish.FormationSpread", Tooltip = "Largest distance between the order targets of the selected units (0 without a formation)" )
        optional<float32> findFormationSpread() const;
        /** @brief 고른 건물(첫 유닛)의 생산 대기열 수입니다. 건물을 고르지 않았거나 같은 오브젝트에 디렉터가 없으면 값이 없다. */
        FUNCTION( Watch = "Skirmish.PrimaryQueue", Tooltip = "Units queued at the primary selected building (empty when no building is selected)" )
        optional<int32> countPrimaryQueue() const;

    private:
        /** @brief 틱 뒤 게임 스레드: 새 판이면 맞추고, 알림을 내고, 시간이 흐르는 동안 입력을 명령으로 바꿉니다. */
        void updateInput( GameObjectManager& manager, SkirmishGameModeComponent& director );
        void submitInput( const GameModeInput& inputMap, SkirmishGameModeComponent& director );
        /** @brief 열린 판에 맞춥니다 — 다른 판의 고르기를 버리고 플레이어 · 상한을 정하고 데이터 이름을 보고 카메라를 맞춘 뒤 조작을 안내합니다. */
        void applyMatch( GameObjectManager& manager, const SkirmishGameModeComponent& director );
        /** @brief 씬 데이터가 준 이름(입력 액션 · 건설 단축키 표 · 관전 프리셋)이 입력 맵과 유닛 카탈로그에 모두 있는지 봅니다. 빠진 것은 모두 오류로 남기고 false 다 — 입력을 읽지 않는다. */
        [[nodiscard]] bool hasValidNames( const SkirmishGameModeComponent& director ) const;
        /** @brief 디렉터의 이번 걸음 알림 가운데 이 화면 사람의 것을 소리 · 로그로 알립니다(보는 사람에 따라 갈리는 알림이라 뷰가 낸다. 유닛이 부서지는 소리처럼 누구에게나 같은 것은 디렉터가 낸다). */
        void playStepEvents( const SkirmishGameModeComponent& director ) const;
        void updateHumanCommands( GameObjectManager& manager, SkirmishGameModeComponent& director, const GameModeInput& inputMap );
        void updateDrag( SkirmishGameModeComponent& director, const GameModeInput& inputMap, const float3& point, bool bPointValid );
        /** @brief 명령 액션(`_orderAction`, 오른쪽 클릭)입니다. 선택한 유닛에 커서 위치로 상황에 맞는 명령(이동, 공격, 채취, 집결)을 냅니다. */
        void issueOrder( SkirmishGameModeComponent& director, const float3& point, bool bQueue );
        void orderBuild( SkirmishGameModeComponent& director, const hashed_string& buildingID, const float3& point );
        void trainFromPrimary( SkirmishGameModeComponent& director, int32 productIndex );
        /** @brief 고른 건물(첫 유닛)의 생산 대기열 마지막 한 줄을 취소합니다(비용은 돌려받는다). 명령 값(`RTSCommandType::CancelTrain`)으로 낸다 — 락스텝도 같은 길이다. */
        void cancelTrainFromPrimary( SkirmishGameModeComponent& director );
        /** @brief 포인터가 가리키는 땅(y = 0) 위치를 반환합니다(`GameModeInput::tryGetCursorPoint`, 기록 · 재생되는 답). 맵 밖이면 false 입니다. */
        [[nodiscard]] bool tryGetGroundPoint( GameObjectManager& manager, const SkirmishGameModeComponent& director, const GameModeInput& inputMap, float3& outPoint ) const;
        /** @brief 같은 오브젝트의 디렉터입니다(감시 값). 없으면 nullptr 입니다. 틱 밖에서만 부릅니다. */
        const SkirmishGameModeComponent* findGameMode() const;

    private:
        PROPERTY( Category = "Scene", DisplayName = "Camera Rig", Tooltip = "Object with the CameraDirectorComponent the mouse is picked through" )
        GameObjectHandle _cameraRig{};
        PROPERTY( Category = "Scene", DisplayName = "Watch Focus", Tooltip = "Camera focus when both players are AI (the whole map); the height is the Watch Camera Preset", Units = m )
        float3 _watchFocus{ 32.0f, 0.0f, 30.0f };
        PROPERTY( Category = "Scene", DisplayName = "Watch Camera Preset", Tooltip = "Camera preset id (camera rig catalog) the match starts with when both players are AI; required" )
        CatalogKey<CameraPresetDef> _watchCameraPreset{};
        PROPERTY( Category = "Input", DisplayName = "Click Slop", Tooltip = "A drag shorter than this counts as a click", Min = 0.0, Units = m )
        float32 _clickDragThreshold{ 0.6f };
        PROPERTY( Category = "Input", DisplayName = "Same Type Range", Tooltip = "Group Modifier + click on an own unit selects the same type within this distance of it (about one screen)", Min = 1.0, Units = m )
        float32 _sameTypeRange{ 16.0f };
        PROPERTY( Category = "Input", DisplayName = "Max Selection", Tooltip = "Most units one selection holds", Min = 1 )
        int32 _maxSelectionCount{ 12 };
        // ---- 입력 액션 — 이름은 입력 맵(팩의 묶음)의 액션이다. 판이 열리면 모두 있는지 본다(hasValidNames) ----
        PROPERTY( Category = "Input Actions", DisplayName = "Select", Tooltip = "Picks a unit or starts a drag box" )
        hashed_string _selectAction{};
        PROPERTY( Category = "Input Actions", DisplayName = "Order", Tooltip = "Context order at the cursor (move, attack, gather, rally)" )
        hashed_string _orderAction{};
        PROPERTY( Category = "Input Actions", DisplayName = "Add To Selection", Tooltip = "Held: select adds, order queues, group number adds" )
        hashed_string _addToSelectionAction{};
        PROPERTY( Category = "Input Actions", DisplayName = "Group Modifier", Tooltip = "Held: a group number assigns the selection" )
        hashed_string _groupModifierAction{};
        PROPERTY( Category = "Input Actions", DisplayName = "Attack Move" )
        hashed_string _attackMoveAction{};
        PROPERTY( Category = "Input Actions", DisplayName = "Hold" )
        hashed_string _holdAction{};
        PROPERTY( Category = "Input Actions", DisplayName = "Stop" )
        hashed_string _stopAction{};
        PROPERTY( Category = "Input Actions", DisplayName = "Patrol", Tooltip = "Arms a patrol; the next left click is the other end" )
        hashed_string _patrolAction{};
        PROPERTY( Category = "Input Actions", DisplayName = "Stance", Tooltip = "Cycles aggressive, defensive, passive" )
        hashed_string _stanceAction{};
        PROPERTY( Category = "Input Actions", DisplayName = "Formation", Tooltip = "Toggles formation moving" )
        hashed_string _formationAction{};
        PROPERTY( Category = "Input Actions", DisplayName = "Unload", Tooltip = "Lets out the units inside the selection" )
        hashed_string _unloadAction{};
        PROPERTY( Category = "Input Actions", DisplayName = "Gate", Tooltip = "Opens or closes the selected gates" )
        hashed_string _gateAction{};
        PROPERTY( Category = "Input Actions", DisplayName = "Trade", Tooltip = "The selected markets sell the most plentiful resource for the scarcest" )
        hashed_string _tradeAction{};
        PROPERTY( Category = "Input Actions", DisplayName = "Replay", Tooltip = "Restarts the match and plays the commands again" )
        hashed_string _replayAction{};
        PROPERTY( Category = "Input Actions", DisplayName = "Jump To Selection", Tooltip = "Moves the camera to the primary selected unit" )
        hashed_string _jumpToSelectionAction{};
        PROPERTY( Category = "Input Actions", DisplayName = "Speed Actions", Tooltip = "Pause, faster and slower" )
        GameSpeedActions _speedActions{};
        PROPERTY( Category = "Input Actions", DisplayName = "Status", Tooltip = "Logs the match status" )
        hashed_string _statusAction{};
        PROPERTY( Category = "Input Actions", DisplayName = "Player Pan", Tooltip = "Camera pan while a human plays (letter keys are commands)" )
        hashed_string _playerPanAction{};
        PROPERTY( Category = "Input Actions", DisplayName = "Spectator Pan", Tooltip = "Camera pan while both players are AI" )
        hashed_string _spectatorPanAction{};
        PROPERTY( Category = "Input Actions", DisplayName = "Train Actions", Tooltip = "One action per product of the primary selected building, in catalog order" )
        vector<hashed_string> _listTrainAction{};
        PROPERTY( Category = "Input Actions", DisplayName = "Cancel Train", Tooltip = "Cancels the last queued unit of the primary selected building and refunds it" )
        hashed_string _cancelTrainAction{};
        PROPERTY( Category = "Input Actions", DisplayName = "Group Actions", Tooltip = "One action per control group (0..9)" )
        vector<hashed_string> _listGroupAction{};
        PROPERTY( Category = "Input Actions", DisplayName = "Build Shortcuts", Tooltip = "Input action and the building it places, one row per building" )
        vector<RTSBuildShortcut> _listBuildShortcut{};

        PROPERTY( RuntimeState )
        RTSSelection _selection{}; ///< 읽기 전에 상한을 건다 — 상한을 넘는 고르기(꾸민 바이트)는 제 코덱이 거절한다
        PROPERTY( RuntimeState )
        uint64 _selectionMatchID{ 0 }; ///< 고르기가 속한 판(되돌린 구간이 실은 것이거나 맞춘 판)
        PROPERTY( Required, Category = "Sound", DisplayName = "Select Sound" )
        hashed_string _selectSound{};
        PROPERTY( Required, Category = "Sound", DisplayName = "Built Sound" )
        hashed_string _builtSound{};
        PROPERTY( Required, Category = "Sound", DisplayName = "Blocked Sound" )
        hashed_string _blockedSound{};
        PROPERTY( Interface = IGroundBoxSource )
        GroundBoxPort<RTSCommandInputComponent> _dragBoxPort{ *this }; ///< 끌기 상자 표시(`GroundBoxViewComponent`)가 읽는다
        PROPERTY( NoSave )
        float3 _dragStart;
        PROPERTY( NoSave )
        float3 _dragPoint;
        PROPERTY( NoSave )
        uint64 _appliedMatchID; ///< 맞춘 판(`SkirmishGameModeComponent::getMatchID`, 0 이면 아직)
        PROPERTY( NoSave )
        uint8 _bNamesValid : 1;
        PROPERTY( NoSave )
        uint8 _bDragging : 1;
        PROPERTY( NoSave )
        uint8 _bDragPointValid : 1;
        PROPERTY( NoSave )
        uint8 _bAttackMovePending : 1;
        PROPERTY( NoSave )
        uint8 _bPatrolPending : 1; ///< 조준이 순찰이다(`_bAttackMovePending` 과 함께 켠다)
        PROPERTY( NoSave )
        uint8                  _bFormation : 1;
        [[maybe_unused]] uint8 _reserved   : 2;
    };
} // namespace sw
