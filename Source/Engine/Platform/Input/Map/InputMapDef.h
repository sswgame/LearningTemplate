/**
 * @file InputMapDef.h
 * @brief 입력 맵의 정의(`InputMapDef` — 액션 · 바인딩 · 레이어 · 파일 기록)와, 그 레이어를 켜고 쌓는 실행 중 상태(`InputMapLayerStack`)를 선언합니다.
 * @details 정의는 값이다 — 장치도 콜백도 프레임 상태도 모르므로 베낄 수 있고, 다시 읽기는 새 정의에 읽어 통과한 것만 맵에 끼운다. 평가와 콜백은 `InputMap` 이 한다
 *          (언리얼 `UInputMappingContext` 와 `UEnhancedPlayerInput` 의 나눔).
 *          두 형식을 한 헤더에 두는 까닭: 가상 커서 겹침 검사가 정의와 지금 켜진 레이어를 함께 본다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/Math.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Base/EngineFwd.h"
#include "Engine/Platform/Input/Core/Key.h"
#include "Engine/Platform/Input/IInputDevice.h"
#include "Engine/Platform/Input/Map/ActionBinding.h"

#include <initializer_list>

namespace sw
{
    class InputMapDef;
    class ValidationContext;
    class XMLDocument;
    class XMLNode;

    /** @brief 묶음 파일 하나의 에셋 id 와 글입니다(`InputMapDef::writeSourceText` 의 글 — `InputMap::loadSourceTexts` 가 읽는다). */
    struct InputMapSourceText
    {
        string _assetPath;
        string _text;
    };

    /**
     * @class InputMapLayerStack
     * @brief 실행 중에 쌓고 켠 레이어입니다. 파일의 켜짐(`LayerDef::_bEnabled`)과 합쳐 레이어가 지금 발화하는지 답합니다.
     * @details 레이어를 번호가 아니라 이름으로 들어서, 맵의 정의를 갈아 끼워도 넣은 쪽(폰 · 미니게임)의 칸이 같은 이름 레이어에 다시 듣는다.
     */
    class SW_API InputMapLayerStack
    {
    public:
        InputMapLayerStack();

        /**
         * @brief 레이어를 스택에 넣어 켭니다. 돌려준 구독이 풀리면 그 칸만 빠집니다. 맵에서는 없는 레이어를 만들어 주는 `InputMap::pushLayer` 로 넣는다.
         * @param bBlockLower true 면 막는 칸이다. 막는 칸은 넣은 순서와 무관하게 막지 않는 칸 위에 선다.
         */
        [[nodiscard]] Subscription push( const hashed_string& layer, bool bBlockLower );
        /** @brief 레이어를 스택에 넣지 않고 켜 둡니다(늘 켜지는 덧층 — 컷씬 건너뛰기). 돌려준 구독이 풀리면 끕니다(파일 · 다른 쪽이 켠 것은 남는다). */
        [[nodiscard]] Subscription enable( const hashed_string& layer );

        /** @brief 지금 LIFO 스택 맨 위 레이어 이름을 반환합니다. 스택이 비었으면 빈 이름입니다. */
        string_view getTopLayer() const;
        /** @brief LIFO 레이어 스택의 이름들입니다(아래부터). */
        void collectLayers( vector<hashed_string>& outListLayer ) const;
        /** @brief 스택 칸마다의 요청 id 입니다(`collectLayers` 와 같은 순서). 같은 이름을 여럿이 밀 수 있어, 게임 기능 범위의 해제 검사는 누가 민 칸인지를 이 값으로 가린다. */
        void collectRequestIDs( vector<uint64>& outListRequestID ) const;

        /** @brief @p def 의 레이어 @p layer 가 지금 발화하면 true 입니다 — 켜져 있고(파일 · 스택 · `enable`) 스택의 막는 칸에 가리지 않은 것입니다. */
        bool isLayerActive( const LayerDef& layer, const InputMapDef& def ) const;
        /** @brief 이름으로 묻는 `isLayerActive` 입니다. @p def 에 없는 레이어는 false 입니다. */
        bool isLayerActive( const hashed_string& layer, const InputMapDef& def ) const;
        /**
         * @brief 두 레이어의 바인딩이 한 번의 누름에 함께 발화할 수 있으면 true 입니다 — 같은 레이어이거나, 둘 다 지금 켜져 있습니다.
         * @details 묶음의 레이어는 파일의 겹침을 나누려고 있어서 게임에서는 함께 켜져 있다. 그래서 플레이어 재배치의 겹침은 같은 레이어만 보면 놓친다(Interact 를 W 로 옮기면 이동과 함께 돈다).
         */
        bool canLayersFireTogether( const hashed_string& layerA, const hashed_string& layerB, const InputMapDef& def ) const;

    private:
        /** @brief 레이어 스택 한 칸입니다(`push`). */
        struct StackEntry
        {
            hashed_string _name{};
            uint64        _id{ 0 };
            bool          _bBlockLower{ false };
        };

        /** @brief 스택 밖에서 켜 둔 요청 하나입니다(`enable`). */
        struct EnableRequest
        {
            hashed_string _name{};
            uint64        _id{ 0 };
        };

        /** @brief 파일 · 스택 · `enable` 가운데 하나라도 켰으면 true 입니다(스택의 가림은 보지 않는다). */
        bool isLayerRequested( const LayerDef& layer ) const;
        /** @brief 칸이나 켜기 요청 @p id 의 구독이 풀렸습니다. */
        void releaseRequest( uint64 id );

    private:
        vector<StackEntry>           _listEntry;         ///< 막지 않는 칸(push 순서, 아래부터) 다음에 막는 칸
        vector<EnableRequest>        _listEnableRequest; ///< 스택 밖에서 켜 둔 요청
        uint64                       _lastRequestID;     ///< 마지막으로 내준 칸 · 요청의 id(0 은 없음)
        Subscription::Target<uint64> _requestTarget;     ///< 칸 · 켜기 요청의 구독. 목록보다 먼저 닫히게 맨 끝에 둔다
    };

    /**
     * @class InputMapDef
     * @brief 입력 맵 하나의 정의입니다 — 액션과 바인딩(지금 값 · 기본 값), 레이어, 읽은 파일의 기록. `<InputMap>` 의 읽기 · 쓰기와 겹침 검사가 여기 있습니다.
     * @details 맵에 끼운 정의는 `InputMap::editDef` 로만 고친다 — 고친 뒤 맵이 바인딩의 눌림 상태를 다시 맞춘다. 고칠 때마다 `getRevision` 이 오르고, 바뀐 바인딩은 새 번호를 받아
     *          (`BindingDef::_revision`) 맵이 무엇을 다시 잡을지 안다.
     */
    class SW_API InputMapDef
    {
    public:
        /** @brief 바인딩 하나입니다 — 지금 값과, `resetActionToDefault` 가 되돌리는 기본 값. 둘을 한 원소에 두어 번호가 어긋날 수 없다. */
        struct BindingDef
        {
            ActionBinding _binding;        ///< 지금 쓰는 바인딩(플레이어 재배치가 바꾼다)
            ActionBinding _defaultBinding; ///< 맵 정의의 바인딩(정의 편집 `setBinding*` 은 둘 다 바꾼다)
            uint32        _revision{ 0 };  ///< 마지막으로 바뀔 때 받은 번호. 한 정의 안에서 바인딩마다 다르다
        };

        /** @brief 액션 하나의 정의입니다(언리얼 `UInputAction` + 매핑 컨텍스트의 몫). 지운 액션의 칸은 번호가 안정되도록 이름 없이 남는다. */
        struct ActionDef
        {
            hashed_string          _name;
            uint32                 _sourceIndex; ///< 이 액션을 정한 묶음 파일 번호(`getSourceAssetPath`)
            InputActionValueType   _valueType;
            uint8                  _bOverride : 1; ///< 앞 파일의 액션을 `<override>` 로 덮은 것이다
            [[maybe_unused]] uint8 _reserved  : 7;
            vector<BindingDef>     _listBinding;

            ActionDef()
                : _name{}
                , _sourceIndex{ 0 }
                , _valueType{ InputActionValueType::Boolean }
                , _bOverride{ SW_FALSE }
                , _reserved{ 0 }
                , _listBinding{}
            {
            }

            /** @brief 지금 바인딩을 차례대로 모읍니다(저장 · 덮인 정의 기록). */
            SW_API vector<ActionBinding> makeCurrentBindings() const;
        };

        InputMapDef();

        // ------------------------------------------------------------------------------
        // 1) 파일 읽기 — 이미 읽은 것 위에 더한다. 빈 정의에 읽으면 묶음의 첫 파일이다. 실패하면 일부만 더해진 채이므로 부르는 쪽(`InputMap`)이 새 정의에 읽고 버린다.
        // ------------------------------------------------------------------------------
        /**
         * @brief 에셋의 `<InputMap>` 을 이 정의에 더합니다. 겹침 검사는 하지 않습니다(`count*Conflicts`).
         * @details 이미 있는 액션 이름, 이미 있는 레이어를 `<layers>` 에 다시 정의한 것, 앞 파일이 이미 적은 `virtualCursor` 는 오류다.
         */
        [[nodiscard]] bool appendFromAsset( const AssetID& assetID );
        /** @brief 에셋 id 없는 글(되돌리기 · 묶음 글)의 `<InputMap>` 을 더합니다. 읽은 파일은 @p sourceAssetPath 로 기록합니다. */
        [[nodiscard]] bool appendFromDetachedText( string_view xmlText, string_view sourceAssetPath );

        // ------------------------------------------------------------------------------
        // 2) 파일 쓰기
        // ------------------------------------------------------------------------------
        /** @brief 읽은 파일 수입니다(`InputMap::loadFromAsset` 은 1, `loadSources` 는 묶음 길이, 파일에서 읽지 않은 정의는 0). */
        uint32 getSourceCount() const { return static_cast<uint32>( _listSource.size() ); }
        /** @brief 읽은 파일 @p sourceIndex 의 에셋 id 입니다. */
        const string& getSourceAssetPath( uint32 sourceIndex ) const { return _listSource[sourceIndex]._assetPath; }
        /**
         * @brief 읽은 파일 @p sourceIndex 의 몫을 그 파일 형식의 글로 만듭니다 — 그 파일이 정한 맵 전체 값 · 레이어 · 액션 · 덮기 · 지우기와, 뒤 파일이 덮거나 지운 그 파일의 원래 정의입니다.
         * @return 형식이 담지 못하는 바인딩이 있으면 false 입니다.
         */
        [[nodiscard]] bool writeSourceText( uint32 sourceIndex, string& outText ) const;
        /** @brief `writeSourceText` 의 글을 @p absPath 에 씁니다. 묶음을 고친 패널이 파일마다 원래 자리로 돌려보낼 때 씁니다. */
        [[nodiscard]] bool saveSourceToAsset( uint32 sourceIndex, const AbsolutePath& absPath ) const;
        /**
         * @brief 레이어, 액션, 현재 바인딩을 `InputMap::loadFromAsset` 이 읽는 `<InputMap>` 정의로 씁니다(에디터 InputMap 패널의 저장).
         * @param absPath 쓸 디스크 경로입니다(에셋 id 는 부르는 쪽이 `AssetPaths::toDiskPath` 로 푼다).
         * @return 파일 형식으로 표현할 수 없는 바인딩이 있거나 쓰지 못하면 false 이며, 이때 파일은 건드리지 않습니다.
         * @details 플레이어의 키 리매핑은 여기에 저장하지 않는다. UserSettings 의 `keyBinding` 설정(사용자 파일)에 저장한다.
         */
        [[nodiscard]] bool saveToAsset( const AbsolutePath& absPath ) const;
        /** @brief `saveToAsset` 이 쓰는 글을 @p outText 에 만듭니다(에디터 InputMap 패널의 문서 되돌리기 글). 형식이 담지 못하는 바인딩이 있으면 false 입니다. */
        [[nodiscard]] bool saveToString( string& outText ) const;

        // ------------------------------------------------------------------------------
        // 3) 바인딩 더하기: InputKey, 키, 패드, 마우스, 1D 합성, 2D 합성, 스틱, 조합 키
        // ------------------------------------------------------------------------------
        /** @brief 바인딩 없이 액션 이름과 값 타입만 등록합니다. 이미 있으면 값 종류만 넓힙니다(Boolean → 축). 에디터에서 이름만 먼저 만들고 바인딩은 나중에 추가할 때 씁니다. */
        void createAction( const hashed_string& action, InputActionValueType valueType = InputActionValueType::Boolean );
        // 아래 bind* 는 레이어를 늘 받는다(빈 이름은 단언). 맵이 정하는 기본 레이어는 없다 — 언리얼 Enhanced Input 도 매핑은 늘 컨텍스트에 속한다.
        void bind( const hashed_string& action, InputKey slot, ActionTrigger trigger, const hashed_string& layer );
        void bind( const hashed_string& action, Key key, ActionTrigger trigger, const hashed_string& layer );
        /**
         * @brief 1D 축 합성 바인딩입니다(negativeSlot: -1.0, positiveSlot: +1.0). 게임패드 버튼 둘(D 패드 위, 아래로 확대)처럼 키가 아닌 장치도 한 축으로 묶을 수 있습니다.
         * @details 두 슬롯이 같은 장치여야 저장된다(`<axis1d source="Gamepad">`). 언리얼 Enhanced Input 의 Axis1D 액션에 버튼 둘(한쪽 Negate)을 매핑하는 것에 해당한다.
         * @param trigger 액션 발화(`wasActionTriggered`) 규칙입니다. 축 값(`getAxis1D`)은 trigger 와 관계없이 누르는 동안 읽힙니다.
         *                축을 매 프레임 읽을 때는 `Down`, 누를 때마다 한 칸씩 넘길 때(무기 교체)는 `Pressed` 를 씁니다.
         */
        void bindAxis1DComposite( const hashed_string& action, InputKey negativeSlot, InputKey positiveSlot, const hashed_string& layer, ActionTrigger trigger = ActionTrigger::Down );
        /** @brief 2D 이동 축 바인딩을 등록합니다(키보드 4방향 합성). */
        void bindVector2D( const hashed_string& action, Key up, Key down, Key left, Key right, float32 deadzone, const hashed_string& layer );
        /**
         * @brief 게임패드 아날로그 스틱 2D 이동 축 바인딩을 등록합니다(데드존, 바깥 데드존, 응답 곡선 가속).
         * @param deadzone 안쪽 데드존입니다. nullopt 면 엔진 입력 설정 `_stickDeadzone` 을 따릅니다.
         * @param axisScale 축마다 배율입니다. 1 이 아니거나 @p bScaleByDelta 면 값이 [-1, 1] 을 넘는 이동량이 되어 마우스 이동(`bindMouseDelta`)과 같은 액션에 합쳐집니다.
         * @param bScaleByDelta 켜면 값에 프레임 시간(초)을 곱합니다. 오른쪽 스틱을 `Look` 에 묶을 때 @p axisScale 을 초당 픽셀로 적으면 프레임률과 무관한 속도가 됩니다.
         * @param axis `Both` 가 아니면 그 성분 하나를 1D 축 값으로 냅니다(액션 값 형식이 Axis1D). 배율은 그 성분의 것(`axisScale` 의 x 또는 y)입니다.
         */
        void bindGamepadStick2D( const hashed_string& action, GamepadStick stick, optional<float32> deadzone, const hashed_string& layer, uint8 padIndex = 0, float32 outerDeadzone = 1.0f, float32 responseExponent = 1.0f,
                                 float2 axisScale = float2{ 1.0f, 1.0f }, bool bScaleByDelta = false, GamepadStickAxis axis = GamepadStickAxis::Both );
        void bindMouseDelta( const hashed_string& action, float32 sensitivity, const hashed_string& layer );
        /**
         * @brief 패드 자이로를 2D 이동량으로 등록합니다. 값은 이번 프레임에 돈 각(도)에 @p scale 을 곱한 것이라 마우스 이동과 같은 액션에 합쳐집니다.
         * @param deadzone 이 각속도(도/초)보다 느린 움직임은 0 입니다(손 떨림 · 센서 바이어스).
         * @param holdAction 조준 중(`GyroAimMode::WhileAiming`)을 판정할 액션입니다. 비면 늘 읽습니다. 이 액션을 자이로보다 앞에 두면 같은 프레임에 판정합니다.
         */
        void bindGamepadGyro( const hashed_string& action, float32 scale, float32 deadzone, const hashed_string& holdAction, const hashed_string& layer, uint8 padIndex = 0 );
        /** @brief 마우스 휠을 1D 축으로 등록합니다. 값은 이번 프레임 휠 이동량(한 칸 = 1, 위가 +)에 @p scale 을 곱한 값이며, 휠을 굴린 프레임에만 0 이 아닙니다. */
        void bindMouseWheel( const hashed_string& action, float32 scale, const hashed_string& layer );
        /** @brief 마우스 드래그로 움직이는 가상 조이스틱 2D 축 바인딩을 등록합니다(앵커는 activationButton 을 누른 지점에 놓입니다). */
        void bindVirtualJoystick2D( const hashed_string& action, MouseButton activationButton, float32 radius, float32 deadzone, const hashed_string& layer, float32 outerDeadzone = 1.0f );
        /** @brief 조합 키(Chord) 바인딩을 등록합니다(예: Ctrl + F7, Shift + W). */
        void bindChord( const hashed_string& action, Key modifierKey, Key triggerKey, ActionTrigger trigger, const hashed_string& layer );
        /**
         * @brief 수정 키 마스크 + 키 바인딩을 등록합니다(예: Ctrl + Shift + S).
         * @details 수정 키는 정확히 그 조합이어야 한다 — 마스크에 없는 수정 키(Ctrl · Shift · Alt · Super)가 눌려 있으면 발화하지 않는다.
         *          요구한 키만 보면 Ctrl+Shift+Z 가 Ctrl+Z 도 함께 발화시킨다. 방아쇠 키 자신이 수정 키면 그 수정 키는 비교에서 뺀다.
         */
        void bindShortcut( const hashed_string& action, Key key, ModifierKey modifierMask, ActionTrigger trigger, const hashed_string& layer );
        void bindAnyKey( const hashed_string& action, const hashed_string& layer );
        /** @brief 만들어 둔 바인딩을 지금 값 · 기본 값으로 든 원소 하나로 액션에 넣습니다. 레이어(`ActionBinding::_layer`)가 없으면 만듭니다. */
        void addBinding( const hashed_string& action, InputActionValueType valueType, const ActionBinding& binding );

        // ------------------------------------------------------------------------------
        // 4) 바인딩 고치기 · 재배치 · 지우기 — 새 입력이 가상 커서와 겹치는지 보는 재배치는 켜진 레이어를 아는 `InputMap::rebindSlot` 이다
        // ------------------------------------------------------------------------------
        /** @brief 바인딩 @p bindIndex 의 발화 규칙을 바꿉니다(에디터용). 액션이나 바인딩이 없으면 false 입니다. */
        [[nodiscard]] bool setBindingTrigger( const hashed_string& action, uint32 bindIndex, ActionTrigger trigger );
        /**
         * @brief 바인딩 @p bindIndex 의 발화 시간(`ActionBinding::_triggerTime`)을 바꿉니다. 0 이하면 맵 전체 값으로 돌아갑니다.
         * @details 맵 정의의 일부라서 기본 바인딩(`resetActionToDefault` 가 되돌리는 대상)에도 같이 적는다. 액션이나 바인딩이 없으면 false 입니다.
         */
        [[nodiscard]] bool setBindingTriggerTime( const hashed_string& action, uint32 bindIndex, Duration time );
        /** @brief 바인딩 @p bindIndex 의 값 부호 뒤집기(`ActionBinding::_bNegate`)를 바꿉니다. 기본 바인딩에도 같이 적습니다. */
        [[nodiscard]] bool setBindingNegate( const hashed_string& action, uint32 bindIndex, bool bNegate );
        /** @brief 바인딩 @p bindIndex 의 MultiTap 횟수(`ActionBinding::_tapCount`)를 바꿉니다. 2 미만은 2 로 올린다. 기본 바인딩에도 같이 적습니다. */
        [[nodiscard]] bool setBindingTapCount( const hashed_string& action, uint32 bindIndex, uint8 tapCount );
        /** @brief 바인딩 @p bindIndex 에 액션 안에서 가리킬 이름(`findBindingIndex`)을 붙입니다. 기본 바인딩에도 같이 적습니다. 바인딩이 없거나 같은 액션의 다른 바인딩이 그 이름을 쓰면 false 입니다. */
        [[nodiscard]] bool setBindingName( const hashed_string& action, uint32 bindIndex, const hashed_string& name );
        /** @brief 바인딩 @p bindIndex 를 이미 있는 레이어 @p layer 로 옮깁니다. 기본 바인딩에도 같이 적습니다. 액션 · 바인딩 · 레이어가 없으면 false 입니다. */
        [[nodiscard]] bool setBindingLayer( const hashed_string& action, uint32 bindIndex, const hashed_string& layer );
        /** @brief 바인딩 @p bindIndex 의 지금 값만 @p binding 으로 바꿉니다(재배치 — 기본 값과 이름은 그대로라 되돌릴 수 있다). 액션 · 바인딩 · 레이어가 없으면 false 입니다. */
        [[nodiscard]] bool setCurrentBinding( const hashed_string& action, uint32 bindIndex, const ActionBinding& binding );
        /**
         * @brief 키보드 바인딩 @p bindIndex 를 키 + 수정 키 마스크로 바꿉니다(단축키 재배치 — 수정 키도 바꾼다). 마스크가 0 이면 단일 키, 아니면 단축키가 됩니다.
         * @details 키보드의 단일 키 · 단축키 바인딩만 바꾼다. `InputMap::rebindSlot` 은 방아쇠 키만 바꿔 Ctrl+D 를 Ctrl+Shift+D 로 옮길 수 없다.
         * @return 액션 · 바인딩이 없거나, 키보드 단일 키 · 단축키가 아니거나, 키가 없거나 모르는 수정 키 비트면 false 입니다.
         */
        [[nodiscard]] bool rebindKeyShortcut( const hashed_string& action, uint32 bindIndex, Key key, ModifierKey modifierMask );
        /**
         * @brief @p action 의 바인딩 @p bindIndex 를 키 + 수정 키로 바꾸고, 그 입력을 가진 @p otherAction 의 바인딩에는 @p action 의 옛 입력을 줍니다.
         * @details 겹침은 상대의 모든 바인딩에서 찾으므로 맞바꾸기도 겹친 그 바인딩을 고친다(첫 바인딩을 고치면 바꾼 뒤에도 겹쳐 한 번 눌러 둘 다 발화한다).
         * @return 상대에게 그 입력이 없거나 어느 쪽이든 바꿀 수 없으면 false 이고 아무것도 바뀌지 않습니다.
         */
        [[nodiscard]] bool swapKeyShortcut( const hashed_string& action, uint32 bindIndex, const hashed_string& otherAction, Key key, ModifierKey modifierMask );
        /** @brief 지정 액션의 바인딩을 처음 등록한 기본 바인딩으로 되돌립니다. */
        bool resetActionToDefault( const hashed_string& action );
        /** @brief 모든 액션의 바인딩을 기본값으로 한꺼번에 되돌립니다. 플레이어 리매핑 파일의 쓰기 · 읽기는 `InputRemapSerializer` 가 맡는다. */
        void resetAllBindingsToDefault();
        /**
         * @brief 바인딩 @p bindIndex 를 지웁니다. 뒤 바인딩의 번호가 당겨집니다. 없으면 false 입니다.
         * @details 맵 정의를 고치는 일이라 기본 바인딩도 함께 지운다(`addBinding` 의 짝). 키만 비우면 파일이 이름 붙이지 못하는 `Unknown` 코드가 저장되어 다음 읽기가 맵 전체를 거절한다.
         */
        [[nodiscard]] bool removeBinding( const hashed_string& action, uint32 bindIndex );
        /**
         * @brief 액션을 지웁니다. 없으면 false 입니다.
         * @details 저장소 칸은 번호가 안정되도록 빈 채로 남는다 — 맵은 그 칸의 `ActionHandle` 을 무효로 하고, 같은 이름을 다시 만들면 새 칸을 쓴다.
         */
        [[nodiscard]] bool removeAction( const hashed_string& action );

        // ------------------------------------------------------------------------------
        // 5) 레이어
        // ------------------------------------------------------------------------------
        /** @brief 레이어를 만듭니다. 이미 있으면 그대로 둡니다. */
        void registerLayer( const hashed_string& name, int32 priority = 0, bool bEnabled = true, bool bBlockLower = false, bool bAlwaysOn = false );
        /** @brief 액션 · 바인딩이 `layer` 로 가리킨 레이어입니다. 없으면 기본값으로 만들고 선언 없는 레이어(`LayerDef::_bImplicit`)로 적어 파일 글에 쓰지 않습니다. */
        void referenceLayer( const hashed_string& name );
        void setLayerEnabled( const hashed_string& layer, bool bEnabled );
        bool hasLayer( const hashed_string& layer ) const;
        /** @brief 레이어들입니다(등록 순서). `ActionBinding::_cachedLayerIndex` 가 이 줄의 번호다. */
        const vector<LayerDef>& getLayers() const { return _listLayer; }
        const LayerDef*         findLayer( const hashed_string& name ) const;
        int32                   getLayerPriority( const hashed_string& layer ) const;
        /** @brief 스택 · `InputMapLayerStack::enable` 과 무관하게 켜진(파일 · `setLayerEnabled`) 레이어 이름들입니다(등록 순서, 항상 켜짐 포함). 게임 기능 범위의 해제 검사가 "스택에는 없는데 켜진 레이어"를 찾는다. */
        void collectEnabledLayers( vector<hashed_string>& outListLayer ) const;

        // ------------------------------------------------------------------------------
        // 6) 액션 · 바인딩 조회
        // ------------------------------------------------------------------------------
        /** @brief 액션이나 바인딩이 바뀔 때마다 오르는 번호입니다. 레이어를 켜고 끄는 것은 올리지 않습니다. */
        uint32                       getRevision() const { return _revision; }
        const vector<hashed_string>& getActionNames() const { return _listActionName; }
        /** @brief 액션 칸들입니다. 지운 액션의 칸(`ActionDef::_name` 이 비었다)도 들어 있어 번호가 안정됩니다. */
        const vector<ActionDef>& getActions() const { return _listAction; }
        /** @brief `getActions` 의 번호입니다. 없는 액션이면 없음입니다. */
        [[nodiscard]] optional<uint32> findActionIndex( const hashed_string& action ) const;
        const ActionDef*               findAction( const hashed_string& action ) const;
        bool                           hasAction( const hashed_string& action ) const;
        /**
         * @brief @p listAction 의 이름이 모두 비어 있지 않고 이 맵에 있으면 true 입니다. 판을 시작하는 곳(`startGame`)이 컴포넌트 PROPERTY 로 받은 액션 이름을 한 번에 확인합니다.
         * @details 빈 이름 · 없는 이름은 하나씩 @p ownerName 과 함께 오류로 남긴다(하나에서 멈추지 않고 모두 알린다). 이름도 정의도 데이터라 철자가 어긋나도 컴파일러가 잡지 못해서다.
         */
        [[nodiscard]] bool hasAllActions( std::initializer_list<const hashed_string*> listAction, string_view ownerName ) const;
        /** @brief 목록 PROPERTY(`vector<hashed_string>`)판입니다. @p expectedCount 와 길이가 다르면 그것도 오류입니다. */
        [[nodiscard]] bool hasAllActions( const vector<hashed_string>& listAction, size_t expectedCount, string_view ownerName ) const;
        /** @brief 액션을 마지막으로 정한 파일 번호입니다(패널이 보이고 저장이 돌려보낸다). 없는 액션이면 없음입니다. */
        [[nodiscard]] optional<uint32> findActionSourceIndex( const hashed_string& action ) const;
        /** @brief 액션이 앞 파일의 것을 `<override>` 로 덮은 것이면 true 입니다. */
        bool isActionOverride( const hashed_string& action ) const;
        /**
         * @brief 액션의 바인딩 하나라도 기본 바인딩과 다르면(플레이어가 다시 묶었으면) true 입니다. 액션이 없으면 false 입니다.
         * @details 사용자 바인딩 저장(`InputRemapSerializer::save`)과 에디터의 "바뀐 단축키" 표시가 이 판정 하나를 쓴다.
         */
        bool          isActionRemapped( const hashed_string& action ) const;
        uint32        getBindingCount( const hashed_string& action ) const;
        ActionTrigger getBindingTrigger( const hashed_string& action, uint32 bindIndex ) const;
        /** @brief 지금 쓰는 바인딩입니다. 없으면 nullptr 입니다. */
        const ActionBinding* getBinding( const hashed_string& action, uint32 bindIndex ) const;
        /** @brief 처음 등록한 기본 바인딩(`resetActionToDefault` 가 되돌리는 대상)입니다. 없으면 nullptr 입니다. */
        const ActionBinding* getDefaultBinding( const hashed_string& action, uint32 bindIndex ) const;
        /** @brief 이름이 @p name 인 바인딩의 번호입니다. 그런 이름이 없으면(빈 이름도) 없음입니다. 번호는 바인딩을 지우면 당겨지므로 저장하지 않는다. */
        [[nodiscard]] optional<uint32> findBindingIndex( const hashed_string& action, const hashed_string& name ) const;
        /** @brief 바인딩 @p bindIndex 가 속한 레이어 이름을 반환합니다. 없으면 빈 이름입니다. */
        hashed_string findBindingLayer( const hashed_string& action, uint32 bindIndex ) const;
        /**
         * @brief @p action 의 바인딩 가운데 @p pAccept 가 받고 장치가 @p device 인(비면 아무 장치) 첫 것입니다(맵 파일의 바인딩 순서). 없으면 nullptr 입니다.
         * @details 자동화의 액션 단계가 누를 바인딩을 이 규칙으로 고르고, 시나리오 녹화가 같은 규칙의 역으로 액션을 찾는다(두 곳이 규칙을 따로 들었다).
         */
        const ActionBinding* findFirstBinding( const hashed_string& action, bool ( ActionBinding::*pAccept )() const, optional<InputDeviceType> device ) const;
        /**
         * @brief 바인딩 @p bindIndex 가 리바인딩으로 바꾸는 슬롯(`BindingTypes::findRebindSlotIndex`)의 현재 키를 반환합니다.
         * @return 액션이나 바인딩이 없거나 키 하나로 바꿀 수 없는 종류면 false 입니다.
         */
        [[nodiscard]] bool tryGetRebindSlot( const hashed_string& action, uint32 bindIndex, InputKey& outSlot ) const;
        /** @brief 위와 같지만 이름이 @p bindingName 인 바인딩의 처음 등록한 기본 값(`resetActionToDefault` 가 되돌리는 대상)의 키를 반환합니다. */
        [[nodiscard]] bool tryGetDefaultRebindSlot( const hashed_string& action, const hashed_string& bindingName, InputKey& outSlot ) const;

        // ------------------------------------------------------------------------------
        // 7) 겹침 검사 — `count*` 는 겹침마다 오류를 남기고 그 수를 반환한다
        // ------------------------------------------------------------------------------
        /**
         * @brief 바인딩 @p bindIndex 와 같은 레이어 · 같은 발화 규칙 · 같은 입력(키 · 수정 키 · 단추)을 다른 액션이 쓰면 그 이름을 @p outOtherAction 에 담고 true 입니다.
         * @details 한 번 눌러 둘이 발화하는 겹침이다. 맵 더하기(`InputMap::appendMap`)와 재배치 창이 같은 검사를 쓴다.
         */
        [[nodiscard]] bool tryGetSameLayerInputConflict( const hashed_string& action, uint32 bindIndex, hashed_string& outOtherAction ) const;
        /** @brief 마지막으로 읽은 파일이 정한 액션의 바인딩 중 같은 레이어에서 같은 발화 규칙 · 같은 입력을 다른 액션이 이미 쓰는 것의 수입니다(`InputMap::appendMap`). */
        [[nodiscard]] uint32 countLastSourceInputConflicts( string_view sourceName ) const;
        /** @brief 맵 전체의 같은 레이어 겹침을 짝마다 한 번 센 수입니다(`InputMap::loadSources`). */
        [[nodiscard]] uint32 countAllSameLayerInputConflicts( string_view sourceName ) const;
        /** @brief 없는 액션을 조준 중 판정(자이로의 hold)에 적은 바인딩의 수입니다. */
        [[nodiscard]] uint32 countUnknownHoldActions( string_view sourceName ) const;
        /**
         * @brief 가상 커서(맵 전체 값 · 레이어 값)가 마우스로 바꾸는 스틱 · 패드 버튼(기본 설정의 A · B, 0 번 패드)을 따로 묶은 바인딩의 수입니다.
         * @details 가상 커서가 꺼져 있으면 0 이다. 읽기(`InputMap::loadFromAsset`)가 0 이 아니면 실패로 돌린다.
         */
        [[nodiscard]] uint32 countVirtualCursorConflicts( string_view sourceName, const InputMapLayerStack& layerStack ) const;
        /**
         * @brief 바인딩 하나가 가상 커서가 마우스로 바꾸는 스틱 · 패드 버튼을 묶는지 보고, 묶으면 알리고 true 를 반환합니다.
         * @details 맵 읽기(`countVirtualCursorConflicts`) · 리바인드 · 사용자 바인딩 읽기(`InputMap::applyUserBindings`)가 같은 검사를 쓴다. 한쪽만 고치면 다른 길로 같은 충돌이 들어온다.
         */
        [[nodiscard]] bool reportVirtualCursorConflict( string_view sourceName, const hashed_string& action, const ActionBinding& binding, const InputMapLayerStack& layerStack ) const;
        /**
         * @brief 레이어 @p listLayer 를 함께 켜도(스택에 쌓아도) 되는지 봅니다 — 그 가운데 하나가 켜는 가상 커서의 스틱 · 버튼을 다른 레이어(늘 켜진 레이어 포함)가 액션에 묶었으면 모두 알리고 false 입니다.
         * @details 맵 읽기는 지금 켜진 레이어만 본다 — 함께 켤 묶음은 그것을 정한 데이터(미니게임 정의)가 읽힐 때 이것으로 본다. 모르는 레이어 이름은 보지 않는다(켤 때 거절된다).
         */
        [[nodiscard]] bool canStackLayers( const vector<hashed_string>& listLayer, string_view sourceName ) const;
        /** @brief 지금 켜는 가상 커서입니다 — 맵 전체 값이 없으면 발화하는 레이어가 적은 값입니다. */
        optional<GamepadStick> findActiveVirtualCursor( const InputMapLayerStack& layerStack ) const;

    private:
        /** @brief 뒤 파일이 덮거나 지운 정의입니다. 맵에서는 사라지지만 파일에는 남아야 하므로 정의한 파일의 기록이 든다. */
        struct SourceActionSnapshot
        {
            hashed_string         _action{};
            InputActionValueType  _valueType{ InputActionValueType::Boolean };
            vector<ActionBinding> _listBinding{};
        };

        /** @brief 묶음이 읽은 파일 하나의 기록입니다. 패널 저장이 파일마다 원래 몫을 돌려보내는 데 쓴다. */
        struct SourceRecord
        {
            string                       _assetPath;
            vector<SourceActionSnapshot> _listShadowed;       ///< 이 파일이 정의했는데 뒤 파일이 덮거나 지운 액션
            vector<hashed_string>        _listRemove;         ///< 이 파일의 `<remove>`
            uint8                        _bVirtualCursor : 1; ///< `virtualCursor` 를 이 파일이 적었다
            [[maybe_unused]] uint8       _reserved       : 7;

            SourceRecord( string_view assetPath, bool bVirtualCursor )
                : _assetPath{ assetPath }
                , _listShadowed{}
                , _listRemove{}
                , _bVirtualCursor{ static_cast<uint8>( bVirtualCursor ? SW_TRUE : SW_FALSE ) }
                , _reserved{ 0 }
            {
            }
        };

        /**
         * @brief 읽은 문서 @p doc 의 `<InputMap>` 을 더합니다 — 맵 전체 값 → 레이어 → 액션 차례이고, 단계가 실패하면 거기서 끝냅니다.
         * @param relativePath 파일 기록에 남길 에셋 id 입니다. @param absPath 오류에 적는 이름입니다.
         */
        [[nodiscard]] bool appendDocument( const XMLDocument& doc, string_view relativePath, string_view absPath );
        /** @brief 맵 전체 값(`virtualCursor`)을 읽습니다. 깨졌거나 앞 파일이 이미 적었으면 false 입니다. */
        [[nodiscard]] bool readMapSettings( const XMLNode& root, ValidationContext& context, bool& outbVirtualCursorWritten );
        /** @brief `<layers>` 블록의 레이어를 등록합니다. 깨진 값은 @p inoutbValid 를 내립니다. */
        void readLayerDefinitions( const XMLNode& root, ValidationContext& context, bool bAppend, bool& inoutbValid );
        /**
         * @brief `<layer>` 원소 하나를 스키마(`InputMapLayerParams`)로 읽어 등록합니다. @p pChildName 은 그 원소가 품을 수 있는 자식 이름입니다(`<layers>` 안은 nullptr, 맨 위는 `action`).
         * @details 맨 위 `<layer>` 는 이미 있는 레이어면 설정을 바꾸지 않고 액션만 담는다. 더하는 파일이 `<layers>` 로 있는 레이어를 다시 정의하면 오류다.
         */
        [[nodiscard]] bool readLayer( const XMLNode& layerNode, ValidationContext& context, bool bAppend, const utf8* pChildName, hashed_string& outName );
        /** @brief 최상위 `<layer>` 와 `<action>`, 차이 원소를 읽습니다. @p bAppend 면 이미 있는 액션 이름이 오류이고, 아니면 차이 원소가 오류입니다. */
        void readActionDefinitions( const XMLNode& root, ValidationContext& context, bool bAppend, bool& inoutbValid );
        /** @brief 차이 원소(`<override>` · `<remove>`)가 가리키는 액션을 찾습니다. 앞 파일에 없거나 이미 덮였거나 이 파일의 것이면 알리고 nullptr 입니다. */
        [[nodiscard]] ActionDef* findDiffTarget( const XMLNode& node, const hashed_string& action, ValidationContext& context );
        /** @brief 지금 정의를 정의한 파일의 기록에 남깁니다(뒤 파일이 덮거나 지우기 직전). */
        void shadowActionDefinition( const ActionDef& action );
        /** @brief `<override>` 하나를 읽습니다 — 앞 파일 액션의 바인딩을 이 원소의 것으로 바꿉니다. */
        void readOverride( const XMLNode& node, ValidationContext& context, bool& inoutbValid );
        /** @brief `<remove>` 하나를 읽습니다 — 앞 파일의 액션을 지웁니다. */
        void readRemove( const XMLNode& node, ValidationContext& context, bool& inoutbValid );
        /** @brief `saveToAsset` · `saveToString` 의 본문입니다 — 맵 전체를 `<InputMap>` 문서로 채운다. 형식이 담지 못하는 바인딩이 있으면 false 입니다. */
        [[nodiscard]] bool fillMapDocument( XMLDocument& outDoc ) const;
        /** @brief `saveSourceToAsset` · `writeSourceText` 의 본문입니다. */
        [[nodiscard]] bool fillSourceDocument( uint32 sourceIndex, XMLDocument& outDoc ) const;

        /** @brief 바인딩 하나와 함께 켜질 수 있는 가상 커서입니다 — 맵 전체 값이 없으면 그 바인딩의 레이어와 함께 발화하는 레이어(`InputMapLayerStack::canLayersFireTogether`)의 값입니다. */
        optional<GamepadStick> findConflictingVirtualCursor( const hashed_string& layer, const InputMapLayerStack& layerStack ) const;
        /** @brief 액션 하나가 비지 않았고 이 맵에 있는지 봅니다(`hasAllActions`). 아니면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool hasActionChecked( const hashed_string& action, string_view ownerName ) const;

        LayerDef&   ensureLayer( const hashed_string& name, int32 priority = 0, bool bEnabled = true, bool bBlockLower = false, bool bAlwaysOn = false );
        ActionDef&  getOrCreateAction( const hashed_string& action, InputActionValueType valueType );
        ActionDef*  editAction( const hashed_string& action );
        BindingDef* editBindingDef( const hashed_string& action, uint32 bindIndex );
        /**
         * @brief 바인딩 하나의 속성을 @p edit 로 고칩니다. 현재 · 기본 두 값에 같이 쓰고 새 번호를 줍니다.
         * @details 편집기의 속성 편집(`setBinding*`)은 맵 정의를 고치는 일이라 기본 값도 바뀌어야 한다. 하나라도 빠지면 `resetActionToDefault` 가 그 속성을 되돌린다.
         * @return 액션이나 바인딩이 없으면 false 입니다.
         */
        template <class TEdit>
        bool editBinding( const hashed_string& action, uint32 bindIndex, TEdit&& edit );

    private:
        unordered_map<hashed_string, uint32> _mapAction;          ///< 액션 이름 → `_listAction` 번호
        unordered_map<hashed_string, uint32> _mapLayer;           ///< 레이어 이름 → `_listLayer` 번호
        vector<ActionDef>                    _listAction;         ///< 액션 칸. 지운 액션도 칸은 남는다
        vector<LayerDef>                     _listLayer;          ///< 레이어. 지우지 않으므로 번호가 안정된다
        vector<hashed_string>                _listActionName;     ///< 살아 있는 액션 이름(만든 순서)
        vector<SourceRecord>                 _listSource;         ///< 읽은 파일(묶음 순서)
        uint32                               _currentSourceIndex; ///< 새로 만드는 액션 · 레이어가 속할 파일. 읽기가 끝나면 마지막 파일이라 패널이 새로 만든 것은 묶음의 차이 파일로 간다
        uint32                               _revision;           ///< `getRevision`
        optional<GamepadStick>               _virtualCursorStick; ///< 맵 전체가 켜는 가상 커서(`<InputMap virtualCursor>`. 레이어 값은 `LayerDef`)
    };
} // namespace sw
