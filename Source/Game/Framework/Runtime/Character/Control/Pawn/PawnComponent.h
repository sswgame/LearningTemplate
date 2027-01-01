/**
 * @file PawnComponent.h
 * @brief 조종 대상(폰)을 정의합니다.
 * @details 조종자가 채운 이번 틱의 의도를 보관하고, 버튼과 아날로그의 이름(스키마), 플레이어가 빙의했을 때의 입력 레이어를 정한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/Radians.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/Component.h"
#include "Engine/World/Object/GameObject/ComponentHandle.h"
#include "Engine/World/Object/GameObject/SpawnedChildKey.h"

#include "Game/Framework/Runtime/Character/Camera/CameraViewRules.h"
#include "Game/Framework/Runtime/Character/Control/Intent/ControlIntent.h"

#include "sw/config/CommonInputActions.gen.h"

#include "Foundation/Reflection/ReflectionMacros.h"

#include <utility>

namespace sw
{
    class PrefabAsset;
    class ControllerComponent;
    class GameObject;
    class GameObjectManager;

    /** @brief 조종자 없이 플레이를 시작한 폰을 누가 쥘지 정합니다. */
    ENUM()
    enum class PawnAutoPossess : uint8
    {
        None = 0, ///< 아무도 빙의하지 않는다. 의도는 0(멈춤, 대기)이다. 탑승자가 내린 탈것이나 관전 대상에 쓴다
        AI,       ///< `_aiControllerPrefab` 을 생성해 빙의시킨다. 비었으면 기본 AI 조종자이고 가만히 서 있다
        // 로컬 플레이어는 끝에 번호 차례로 잇는다 — `PawnComponent::findPlayerIndex` 가 `Player0` 부터 센다. 플레이어가 아닌 값은 `Player0` 앞에 더한다.
        Player0, ///< 로컬 플레이어 0 의 조종자(없으면 조종 시스템이 하나 생성한다)
        Player1, ///< 로컬 플레이어 1 의 조종자(로컬 멀티 — `InputUsers::open` 가 연 사용자의 장치로 조종한다)
        Player2, ///< 로컬 플레이어 2
        Player3, ///< 로컬 플레이어 3
    };

    /**
     * @brief 폰이 싣는 조종 상태입니다(`PawnComponent::captureControlState` · `restoreControlState`). 의도와 쥔 조종자의 바라보는 쪽, 남은 조종 회전 요청 · 오프셋입니다.
     * @details 자동 빙의가 세운 조종자는 폰이 세운 파생이라(`Component::recordSpawnedChild`) 그 상태는 폰 오브젝트 상태의 파생 몸 기록으로 실린다(`ComponentStateCodec::captureObject`).
     */
    struct SW_GAME_API PawnControlState
    {
        float32 _controlYaw{ 0.0f };
        float32 _controlPitch{ 0.0f };
        // 쥔 조종자의 조종 회전(의도에 싣기 전의 양자화하지 않은 값)이다. 쥔 조종자가 없으면 의도의 회전과 같다.
        // AI 조종자는 파생 몸이라 코덱 바이트만 실리고 RuntimeState 칸(`ControllerComponent::_controlYaw`)이 빠진다. 의도의 회전(0.0001 rad 격자)으로 되돌리면 회전 속도로 도는 AI 의 다음 판단이 기록과 갈린다.
        float32 _controllerYaw{ 0.0f };
        float32 _controllerPitch{ 0.0f };
        // 다음 조종 프레임이 조종자에 넣을 요청 · 오프셋(`requestControlRotation` · `addControlRotationOffset`, 고정소수점). 키가 그 사이에 찍히면(스폰 직후 빙의 전의 적) 이것을 버린 재생이 다음 틱에 갈린다.
        int32 _requestedYawUnits{ 0 };
        int32 _requestedPitchUnits{ 0 };
        int32 _yawOffsetUnits{ 0 };
        int32 _pitchOffsetUnits{ 0 };
        uint8 _bRotationRequested{ SW_FALSE };

        /** @brief 앞을 보고 남은 회전 요청 · 오프셋도 없으면 true 입니다(쓸 것이 없다). */
        bool isEmpty() const
        {
            return _controlYaw == 0.0f && _controlPitch == 0.0f && _controllerYaw == 0.0f && _controllerPitch == 0.0f && _bRotationRequested == SW_FALSE && _yawOffsetUnits == 0 && _pitchOffsetUnits == 0;
        }
        /** @brief 머리말 없이 칸만 싣습니다. 읽을 때 유한하지 않은 각을 거절한다. */
        void serializeState( StateIO& io );
    };

    /**
     * @class PawnComponent
     * @brief 폰 오브젝트에 하나 붙습니다. 같은 오브젝트의 이동, 무기, 탑승 컴포넌트는 이 컴포넌트의 의도만 읽습니다.
     * @details 이동, 무기, 탑승 컴포넌트는 InputMap 이나 InputSubsystem 를 읽지 않는다.
     *          의도는 조종 시스템(`ControlSystem`, 씬 프레임 단계 `FrameSystems`)이 틱 전에 게임 스레드에서 쓰고, 틱(병렬) 동안에는 읽기만 한다.
     *          조종자가 없으면 이동, 버튼, 아날로그가 0 이고 조종 회전은 마지막 값을 지킨다.
     *          언리얼의 `APawn` 에 해당한다. 언리얼은 폰이 입력 컴포넌트에 바인딩하지만, 여기서는 조종자가 의도 구조체 하나를 채운다.
     *          그래서 플레이어와 NPC 의 이동 코드가 하나이다.
     */
    REFLECT( Category = "Control", DisplayName = "Pawn", Tooltip = "Something a controller can possess; movement and actions read only its control intent" )
    class SW_GAME_API PawnComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( PawnComponent );
        /** @brief 병렬 틱 중 남이 읽어도 됩니다. 이 컴포넌트는 틱이 없고, 의도는 조종 시스템이 틱 전에 쓰며, 틱이 쓰는 회전 요청은 원자이고 읽는 함수가 없습니다. */
        static constexpr bool kTickReadSafe = true;

        /** @brief 자동 빙의가 이 폰을 위해 세운 AI 조종자의 파생 차례 열쇠입니다(`Component::recordSpawnedChild`). 폰 하나가 조종자 하나만 세운다. */
        static constexpr SpawnedChildKey kSpawnedControllerKey = SpawnedChildKey::make( 0, 0 );

        explicit PawnComponent( GameObject& owner );
        ~PawnComponent() override = default;

        /** @brief 상태에서 되살린 폰이 세운 조종자의 상태를 실어 왔으면 자동 빙의(AI)를 지금 합니다. 아니면 조종 시스템의 다음 프레임에 한다(`ControlSystem::autoPossess`). */
        void onBeginPlay() override;
        /**
         * @brief 풀 반환: 빙의를 풀고(자동 빙의가 이 폰을 위해 세운 AI 조종자는 지운다) 의도 · 조종 회전 요청을 비우고 자동 빙의를 다시 하게 둡니다.
         * @details 다시 켜진 뒤 조종 시스템이 갓 스폰한 폰처럼 다시 빙의시킨다 — 꺼져 있는 동안은 쥐지 않는다(`ControlSystem::autoPossess`).
         */
        [[nodiscard]] SpawnStateReset resetToSpawnState() override;

        /**
         * @brief 조종 상태(`PawnControlState`)입니다. 바라보는 쪽은 빙의가 폰의 의도에서 잇는 값이라(`ControllerComponent::possess`) 이것이 없으면 불러온 플레이어가 늘 같은 쪽을 본다.
         * @details 앞(0)을 보고 남은 회전 요청 · 오프셋도 없으면 쓰는 것이 없다.
         */
        SW_DECLARE_STATE_IO( StateReadMode::InPlace );

        /** @brief 이번 틱의 의도입니다. */
        const ControlIntent& getIntent() const { return _intent; }
        FUNCTION( Watch = "Pawn.ControlYaw", Tooltip = "Control yaw of the pawn on target (radians)" )
        float32 getControlYaw() const { return _intent._controlYaw; }
        FUNCTION( Watch = "Pawn.ControlPitch", Tooltip = "Control pitch of the pawn on target (radians, up is +)" )
        float32 getControlPitch() const { return _intent._controlPitch; }
        /** @brief 버튼 이름의 인덱스(스키마 순서)입니다. 없거나 `ControlIntent::kButtonCount` 번째 뒤면 비어 있습니다. 버튼을 목록으로 드는 쪽(`EmoteComponent`)이 시작할 때 한 번 찾아 둡니다. */
        optional<int32> findButton( const hashed_string& name ) const;
        /**
         * @brief `findButton` 과 같되 스키마에 없는 이름을 이름마다 한 번 오류로 알립니다(빈 이름은 알리지 않는다 — 그 기능을 쓰지 않는다는 뜻이다).
         * @details 폰의 지금 의도가 아닌 의도(되감기 · 예측이 넘긴 것)를 읽는 이동 컴포넌트가 버튼 이름 칸을 이것으로 풀어 `ControlIntent::isDown` · `wasTriggered` 에 넘긴다.
         */
        optional<int32> findNamedButton( const hashed_string& name ) const;
        /** @brief 의도 칸(`ControlIntent::kButtonCount`)에 드는 버튼 수입니다. 그 뒤의 이름은 조종자가 채우지 않습니다. */
        int32 getButtonCount() const;
        /**
         * @brief @p component 와 같은 오브젝트에 붙은 폰에서 버튼 @p name 의 인덱스를 찾습니다. 폰이 없거나 이름이 비었으면 비어 있습니다. 스키마에 없는 이름은 이름마다 한 번 알립니다.
         * @details 버튼을 표로 드는 컴포넌트(`BattleCommandComponent`)와 버튼이 있을 때만 틱을 켜는 화면이 시작할 때 쓴다. 버튼 이름 칸 하나를 보는 컴포넌트는 번호를 찾아 두지 않고 `isNamedButtonDown` · `wasNamedButtonTriggered` 로 묻는다.
         */
        static optional<int32> findOwnerButton( const Component& component, const hashed_string& name );
        /** @brief 아날로그 이름의 인덱스입니다. 없거나 `ControlIntent::kAnalogCount` 번째 뒤면 비어 있습니다. */
        optional<int32> findAnalog( const hashed_string& name ) const;
        bool            isButtonDown( optional<int32> buttonIndex ) const { return _intent.isDown( buttonIndex ); }
        bool            wasButtonTriggered( optional<int32> buttonIndex ) const { return _intent.wasTriggered( buttonIndex ); }
        /**
         * @brief 버튼 @p name 을 누르고 있는지 · 이번에 눌렸는지입니다. 빈 이름과 스키마에 없는 이름은 false 이고, 없는 이름은 이름마다 한 번 알립니다.
         * @details 버튼을 쓰는 컴포넌트는 이름 칸(`PROPERTY` `hashed_string`) 하나만 두고 이것으로 묻는다 — 찾은 번호 칸과 시작할 때 찾는 줄을 버튼마다 따로 적지 않는다.
         *          스키마는 `ControlIntent::kButtonCount`(32) 이름 안의 해시 비교다(유니티 `Input.GetButton` · Godot `Input.is_action_pressed` 도 부를 때마다 이름으로 찾는다).
         */
        bool isNamedButtonDown( const hashed_string& name ) const { return isButtonDown( findNamedButton( name ) ); }
        bool wasNamedButtonTriggered( const hashed_string& name ) const { return wasButtonTriggered( findNamedButton( name ) ); }

        /** @brief 지금 쥔 조종자 컴포넌트입니다. 없으면 무효 핸들입니다. */
        const TComponentHandle<ControllerComponent>& getController() const { return _controller; }
        bool                                         isPossessed() const { return _controller.isValid(); }
        /**
         * @brief 탈것을 모는 동안 이 폰 대신 탈것을 쥔 조종자를 적습니다(무효면 내렸다). 좌석만 부릅니다.
         * @details 빙의는 탈것으로 옮겨 가도 이 몸의 플레이어는 그대로다(언리얼은 탈것을 모는 동안에도 폰의 `PlayerState` 가 남는다). 이것이 없으면 탄 사람이 준 피해 · 받은 물건의 주인을
         *          찾지 못한다(`findControllerObject`).
         */
        void setRidingController( const TComponentHandle<ControllerComponent>& controller ) { _ridingController = controller; }
        /** @brief 자동 빙의 @p autoPossess 가 로컬 플레이어의 것이면 그 번호입니다. 아니면(없음 · AI) 없음입니다. */
        static optional<uint32> findPlayerIndex( PawnAutoPossess autoPossess );
        /**
         * @brief @p pawnObject 의 폰을 쥔 조종자의 오브젝트입니다(탈것을 모는 중이면 탈것을 쥔 그 조종자). 폰이나 조종자가 없으면 nullptr 입니다.
         * @details 조종자 쪽 상태(플레이어 상태 · 가방 · 지갑)를 폰에서 찾는 길은 이것 하나다(언리얼 `APawn::GetController` → 그 `PlayerState`).
         */
        [[nodiscard]] static GameObject* findControllerObject( const GameObjectManager& manager, const GameObject& pawnObject );
        /** @brief @p controllerObject 의 조종자가 쥔 폰의 오브젝트입니다(`findControllerObject` 의 반대). 조종자나 폰이 없으면 nullptr 입니다. */
        [[nodiscard]] static GameObject* findPawnObject( const GameObject& controllerObject );
        /** @brief 조종 회전에 더할 것(반동, 피격 흔들림)을 쌓습니다. 조종자가 다음 틱의 조종 회전에 넣습니다. 틱 안에서 여러 컴포넌트가 불러도 됩니다(원자적 합). */
        void addControlRotationOffset( float32 deltaYaw, float32 deltaPitch );
        /**
         * @brief 조종 회전을 이 값(라디안, 피치는 위가 +)으로 두라고 요청합니다. 다음 틱 전에 조종 시스템이 조종자(없으면 이 폰의 의도)에 넣습니다.
         * @details 시작 시점이나 코드가 정한 시선에 쓴다. 앞서 쌓인 오프셋은 버린다. 부른 쪽이 지금 시점에서 계산한 값에 이미 오프셋이 담겨 있기 때문이다.
         *          틱 안에서 불러도 된다(원자적). 한 틱에 여러 번 부르면 마지막 것이 남는다.
         */
        void requestControlRotation( float32 yaw, float32 pitch );
        /** @brief 자기 오브젝트가 링크를 넘었으면 조종 요를 돌립니다. 피치는 두고(조종 시선은 곧게 선 것으로 친다) 1인칭 · 3인칭 카메라가 이 요를 따릅니다. */
        void onLinkTraversed( const GameObject& traveler, const SceneLinkTransform& link ) override;

        const vector<hashed_string>& getButtonNames() const { return _listButton; }
        void                         setButtonNames( const vector<hashed_string>& listButton ) { _listButton = listButton; }
        const vector<hashed_string>& getAnalogNames() const { return _listAnalog; }
        void                         setAnalogNames( const vector<hashed_string>& listAnalog ) { _listAnalog = listAnalog; }
        const hashed_string&         getMoveAction() const { return _moveAction; }
        /** @brief 이동 축 액션 이름입니다(빈 이름: 이동 없음 — 입력 맵에 묻지 않는다). 코드로 만든 폰 · 테스트가 쓴다. 씬의 폰은 PROPERTY 가 채운다. */
        void                 setMoveAction( const hashed_string& moveAction ) { _moveAction = moveAction; }
        const hashed_string& getLookAction() const { return _lookAction; }
        /** @brief 보기 축 액션 이름입니다(빈 이름: 보기 없음 — 입력 맵에 묻지 않는다). 코드로 만든 폰 · 테스트가 쓴다. 씬의 폰은 PROPERTY 가 채운다. */
        void                 setLookAction( const hashed_string& lookAction ) { _lookAction = lookAction; }
        const hashed_string& getUpAction() const { return _upAction; }
        /** @brief 플레이어가 쥔 동안 입력 레이어 스택에 쌓을 레이어들입니다(아래부터). 비었으면 스택을 건드리지 않아 켜진 레이어가 모두 삽니다. */
        const vector<hashed_string>& getInputLayers() const { return _listInputLayer; }
        /** @brief 눌린 순간의 조종 회전을 의도에 싣게 할 버튼 이름입니다(서브틱 입력). 비었으면 싣지 않는다. */
        const hashed_string& getTriggerLookButton() const { return _triggerLookButton; }
        float32              getMaxPitch() const { return _maxPitch.radians(); }
        PawnAutoPossess      getAutoPossess() const { return _autoPossess; }
        void                 setAutoPossess( PawnAutoPossess autoPossess ) { _autoPossess = autoPossess; }
        /** @brief 플레이어가 쥔 동안 커서를 창 가운데에 잠그고 숨기기를 바라는지 나타냅니다(1인칭). 플레이어 조종자가 걸고, 잠금 토글 액션(Esc)이 풀고 다시 겁니다. */
        bool          needsMouseLock() const { return _bLockMouse; }
        const string& getAIControllerPrefab() const { return _aiControllerPrefab.path(); }
        /** @brief 이 폰을 따라가는 화면 카메라의 시점 규칙입니다(`CameraDirectorComponent` 가 읽는다). 비면 규칙이 없습니다. */
        const CameraViewRules& getCameraView() const { return _cameraView; }
        /** @brief 이 폰의 의도를 내는 네트워크 연결입니다. 0 이면 로컬이며, 빙의를 따라갑니다. 탈것은 운전석 조종자의 연결입니다. */
        uint32 getInputPeer() const { return _inputPeer; }
        /**
         * @brief 이 폰의 의도를 내는 네트워크 연결 id 입니다(서버에서 이 폰을 가진 연결 — 언리얼 `APawn::GetNetConnection` 자리). 로컬이거나 쥔 조종자가 없으면 없음입니다.
         * @details 입력 피어는 연결 id + 1 이다(`ControllerComponent::setInputConnection`). 해석은 여기 한 곳이다.
         */
        optional<int32> findInputConnection() const { return _inputPeer != 0 ? optional<int32>{ static_cast<int32>( _inputPeer - 1u ) } : optional<int32>{}; }

    protected:
        /** @brief 레지스트리에 등록하고, 조종 시스템이 없으면 매니저에 붙입니다. */
        void onRegister( GameObjectManager& manager ) override;
        /** @brief 조종자와의 끈을 끊고 레지스트리에서 빠집니다. */
        void onUnregister( GameObjectManager& manager ) override;

    private:
        friend class ControlSystem;
        friend class ControllerComponent;

        void applyIntent( const ControlIntent& intent ) { _intent = intent; }
        /** @brief 누름 · 축은 두고 발동 사건만 지웁니다. */
        void clearTriggers() { _intent._listTrigger.clear(); }
        /** @brief 조종자가 없을 때의 처리입니다. 이동, 버튼, 아날로그를 0 으로 두고 조종 회전은 그대로 둡니다. */
        void clearMotion();
        /** @brief 쌓인 조종 회전 오프셋(요와 피치)을 꺼내고 0 으로 돌립니다. */
        float2 consumeControlRotationOffset();
        /** @brief `requestControlRotation` 이 남긴 값을 꺼냅니다. 없으면 false 입니다. */
        bool consumeControlRotationRequest( float2& outRotation );
        /** @brief 조종자 없는 폰의 조종 회전에 요청과 오프셋을 넣습니다. 피치는 상한에서 자르며, 쥔 이가 없어도 코드가 정한 시선과 반동이 남습니다. */
        void applyPendingControlRotation();
        /** @brief 조종자의 빙의를 풀고, 자동 빙의가 이 폰을 위해 세운 조종자면 그 오브젝트를 지웁니다(지연 삭제). 끈(`_controller`)은 부르는 쪽이 비웁니다. */
        void releaseController( GameObjectManager& manager );
        /** @brief 뜬 조종 상태를 되돌립니다. */
        void restoreControlState( const PawnControlState& state );
        /** @brief 지금 조종 상태를 뜹니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        PawnControlState captureControlState() const;

    private:
        PROPERTY( Category = "Control", DisplayName = "Buttons", Tooltip = "Intent button names in bit order (an InputMap action of the same name drives each for a player)" )
        vector<hashed_string> _listButton{};
        PROPERTY( Category = "Control", DisplayName = "Analogs", Tooltip = "Intent analog names (an InputMap 1D action of the same name drives each for a player)" )
        vector<hashed_string> _listAnalog{};
        PROPERTY( Category = "Control", DisplayName = "Move Action", Tooltip = "InputMap 2D action a player controller reads as the move axes (empty: none)" )
        hashed_string _moveAction{ CommonInputActions::kMove };
        PROPERTY( Category = "Control", DisplayName = "Look Action", Tooltip = "InputMap 2D action a player controller adds to the control rotation (empty: none)" )
        hashed_string _lookAction{ CommonInputActions::kLook };
        PROPERTY( Category = "Control", DisplayName = "Up Action", Tooltip = "InputMap 1D action for up and down (swim, fly); empty = none" )
        hashed_string _upAction{};
        /// 스택에 무엇이 있으면 스택 밖 레이어는 꺼진다 — 그래서 레이어 하나가 아니라 이 폰이 쓰는 레이어 전부를 적는다(미니게임 정의의 `inputContexts` 와 같은 뜻).
        PROPERTY( Category = "Control", DisplayName = "Input Layers", Tooltip = "InputMap layers pushed while a player possesses this pawn - only stacked layers stay live, so list every layer its actions use; empty = none" )
        vector<hashed_string> _listInputLayer{};
        PROPERTY( Category = "Control", DisplayName = "Trigger Look Button", Tooltip = "Intent button whose press instant carries the control rotation at that moment (a shot fires along the look at the click, not at the frame end); empty = none" )
        hashed_string _triggerLookButton{};
        PROPERTY( Category = "Control", DisplayName = "AI Controller Prefab", Tooltip = "Spawned to possess this pawn when Auto Possess is AI (empty: a plain AI controller)" )
        AssetRef<PrefabAsset> _aiControllerPrefab;
        PROPERTY( Category = "Control", DisplayName = "Max Pitch", Min = 0.0, Max = 90.0, Tooltip = "Largest look up or down angle of the control rotation", Meta = "Shape=None" )
        Radians _maxPitch{ Radians::fromRadians( 1.4f ) };
        PROPERTY( Category = "Control", DisplayName = "Auto Possess", Tooltip = "Who takes this pawn when play starts without a controller" )
        PawnAutoPossess _autoPossess{ PawnAutoPossess::None };
        PROPERTY( Category = "Control", DisplayName = "Camera View", Tooltip = "Camera preset shown, or the presets the player may choose from, while the view camera follows this pawn" )
        CameraViewRules _cameraView{};

        PROPERTY( NoSave )
        uint8 _bAutoPossessDone : 1; ///< 자동 빙의를 한 번 시도했다(실패해도 다시 하지 않는다 — 풀 반환만 되돌린다)
        PROPERTY( Category = "Control", DisplayName = "Lock Mouse", Tooltip = "Lock and hide the cursor while a player possesses this pawn (first person); the player's mouse lock action toggles it" )
        uint8 _bLockMouse : 1;
        PROPERTY( NoSave )
        uint8                  _bPendingControllerRotation : 1; ///< `_pendingController*` 가 아직 빙의를 기다린다
        [[maybe_unused]] uint8 _reserved                   : 5;
        PROPERTY( CustomSave )
        ControlIntent _intent;
        PROPERTY( NoSave )
        TComponentHandle<ControllerComponent> _controller; ///< 쥔 조종자 컴포넌트
        PROPERTY( NoSave )
        TComponentHandle<ControllerComponent> _ridingController; ///< 탈것을 모는 동안 탈것을 쥔 조종자(`setRidingController`)
        PROPERTY( NoSave )
        atomic<int32> _yawOffsetUnits; ///< 쌓인 요 오프셋(`kRotationOffsetUnitsPerRadian` 단위 고정소수점)
        PROPERTY( NoSave )
        atomic<int32> _pitchOffsetUnits; ///< 쌓인 피치 오프셋
        PROPERTY( NoSave )
        atomic<int32> _requestedYawUnits; ///< 요청된 조종 요(오프셋과 같은 단위)
        PROPERTY( NoSave )
        atomic<int32> _requestedPitchUnits; ///< 요청된 조종 피치
        PROPERTY( NoSave )
        atomic<bool> _bRotationRequested; ///< 요청 값이 남아 있다(값을 쓴 뒤 release 로 설정한다)
        PROPERTY( NoSave )
        uint32 _inputPeer; ///< 의도를 내는 연결(0 = 로컬)
        PROPERTY( NoSave )
        float32 _pendingControllerYaw; ///< 조종자 없이 되살린 조종자 요. 다음 빙의가 받는다(`ControllerComponent::possess`)
        PROPERTY( NoSave )
        float32 _pendingControllerPitch; ///< 조종자 없이 되살린 조종자 피치
    };
} // namespace sw
