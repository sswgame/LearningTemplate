/**
 * @file InputMap.h
 * @brief 입력 액션을 정의하고 매 프레임 평가하는 통합 InputMap 을 선언합니다.
 * @details `ActionBinding` 하나로 단일 슬롯, 1D/2D 합성 축, 스틱, 조합 키를 모두 표현한다.
 *          액션은 `ActionPhase` 상태 머신(Started, Ongoing, Triggered, Completed, Canceled)으로 평가하고,
 *          모디파이어 파이프라인(데드존, 축 반전, 감도 배율, 바인딩마다 부호 뒤집기)을 거친다. 시간을 쓰는 트리거는 바인딩마다 시간을 둘 수 있다.
 *          그 밖에 LIFO 컨텍스트 스택, 이벤트 델리게이트 디스패치, 맵 정의 XML 직렬화를 제공한다(언리얼 Enhanced Input 의 매핑 컨텍스트 + 모디파이어 · 트리거 자리).
 *          맵 둘레의 일은 협력 클래스가 맡는다 — 선입력 · 격투 커맨드는 `InputActionBuffer`(`getActionBuffer`), 플레이어 설정 · 토글은 `InputAccessibilitySettings`
 *          (`getAccessibilitySettings`), 플레이어 리매핑 파일은 `InputRemapSerializer`, UI 글리프는 `InputGlyphResolver`.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/PagedArray.h"
#include "Core/Container/RingBuffer.h"
#include "Core/Container/array.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/SubscriptionList.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetReadTrace.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Platform/Input/Core/GamepadButton.h"
#include "Engine/Platform/Input/Core/Key.h"
#include "Engine/Platform/Input/IInputDevice.h"
#include "Engine/Platform/Input/Map/ActionBinding.h"
#include "Engine/Platform/Input/Map/InputTriggerEvaluator.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

#include <initializer_list>

// 플레이어마다의 입력 설정(감도 · 축 반전 · 데드존 · 대각선 정규화 · 토글 액션)을 선언합니다.
// `InputMap` 이 들고, 맵을 다시 읽어도 남는다(언리얼 Enhanced Input 의 `UEnhancedInputUserSettings` 자리).
namespace sw
{
    class ValidationContext;
    ENUM()
    enum class DeadzoneShape : uint8
    {
        Radial = 0, ///< 360도 원형 거리 기반 데드존(자유 이동).
        Axial,      ///< X/Y 독립 십자형 데드존(4방향 그리드, 플랫포머).
    };

    ENUM()
    enum class DigitalNormalization : uint8
    {
        Circular = 0,    ///< 대각선 입력의 반경을 1.0 으로 정규화한다(표준 3D/FPS 액션).
        IndependentAxes, ///< X/Y 를 각각 독립적으로 1.0 까지 유지한다(2D 그리드, 탑다운).
    };

    /** @brief 자이로 조준을 언제 쓰는지입니다(`controls.gyroAim`). */
    ENUM()
    enum class GyroAimMode : uint8
    {
        Off = 0,
        WhileAiming, ///< 바인딩의 `hold` 버튼을 누른 동안만. `hold` 가 없는 바인딩은 늘 씁니다.
        Always,
    };

    /**
     * @class InputAccessibilitySettings
     * @brief 플레이어마다의 입력 설정입니다. 값 칸은 그대로 읽고 쓰고, 토글 액션 목록만 함수로 바꿉니다.
     */
    class SW_API InputAccessibilitySettings
    {
    public:
        float2               _mouseSensitivity;
        float2               _gamepadSensitivity;
        float32              _stickDeadzoneOverride; ///< 게임패드 스틱 바인딩의 안쪽 데드존을 덮어쓴다. 0 미만이면 바인딩마다의 값(`ActionBinding::_stickDeadzone`)
        float32              _gyroSensitivity;       ///< 자이로 바인딩 값의 배율
        DeadzoneShape        _deadzoneShape;
        DigitalNormalization _digitalNormalization;
        GyroAimMode          _gyroMode;
        uint8                _bInvertX : 1;
        uint8                _bInvertY : 1;

    public:
        InputAccessibilitySettings();

        /**
         * @brief 액션 @p action 을 토글 액션(한 번 눌러 켜고 다시 눌러 끈다 — 조준 · 달리기)으로 두거나 뺍니다.
         * @details 액션이 아직 없어도 된다. 맵이 그 이름의 액션을 만들면 그때부터 토글로 평가한다(`InputMap::isActionToggled`).
         */
        void setToggleAction( const hashed_string& action, bool bToggle );
        bool isToggleAction( const hashed_string& action ) const;

    private:
        vector<hashed_string> _listToggleAction; ///< 토글 액션 이름. 몇 개뿐이라 선형으로 찾는다
    };

    // 선입력 버퍼와 격투 게임식 커맨드 판정(최근 트리거된 액션 이력)을 담습니다. `InputMap` 이 한 개를 들고 프레임마다 진행합니다.
    // - `bufferAction` · `consumeBufferedAction`: 공격 버튼을 살짝 일찍 눌러도 인정해 주는 선입력 유예 링 버퍼입니다.
    // - `wasCommandSequenceTriggered`: 최근 트리거된 액션 이력에서 주어진 순서가 시간 창 안에 나왔는지 검사합니다.
    // - `wasCommandPatternTriggered`: "236P"(하, 우하, 우 + 펀치) 같은 넘패드 표기를 액션 이름 시퀀스로 바꿔 위 판정에 맡깁니다.
    // 매핑(바인딩 · 레이어 · 평가)과 갈라 둔 까닭은 상태와 수명이 다르기 때문입니다. 매핑은 데이터에서 오고, 이 버퍼는 게임플레이가 프레임마다 쓰고 비웁니다.
    // 언리얼은 Enhanced Input 이 매핑을 맡고 콤보 · 선입력은 게임플레이 쪽(GAS 의 입력 버퍼 등)이 맡는 것과 같은 나눔입니다.
    // 틱 단위로 결정적인 격투 커맨드(롤백 넷코드, 바라보는 쪽 뒤집기)는 GameFramework 의 `InputCommandBuffer` 가 맡습니다. 이 버퍼는 실시간 액션 이력입니다.
    /**
     * @class InputActionBuffer
     * @brief 선입력 링 버퍼와 커맨드 이력 링 버퍼입니다.
     */
    class SW_API InputActionBuffer
    {
    public:
        InputActionBuffer();

        void clear();
        /** @brief 시간을 진행하고, 만료된 선입력과 이력 보관 시간(`kHistorySeconds`)이 지난 커맨드를 지웁니다. */
        void update( float32 deltaSeconds );
        /** @brief 이번 프레임에 트리거된 액션을 이력에 남깁니다(`InputMap::update` 가 부른다). */
        void recordTriggered( const hashed_string& action );

        /** @brief 선입력을 @p expiration 동안 남깁니다. 유예는 게임마다 다른 손맛 값이라 부르는 쪽(게임 데이터)이 정한다. */
        void bufferAction( const hashed_string& action, Duration expiration );
        bool consumeBufferedAction( const hashed_string& action );

        /** @brief @p maxWindow 안에 커맨드 시퀀스(예: ["Down", "DownRight", "Right", "Attack"])가 이어서 입력됐는지 검사합니다. 시간 창은 기술마다 달라 부르는 쪽이 넘긴다. */
        bool wasCommandSequenceTriggered( const vector<hashed_string>& listSequence, Duration maxWindow ) const;
        bool wasCommandPatternTriggered( const hashed_string& pattern, Duration maxWindow ) const;

    private:
        static constexpr uint32   kMaxBufferedActions = 16;
        static constexpr uint32   kMaxCommandHistory  = 32;
        static constexpr Duration kHistorySeconds     = Duration::fromSeconds( 2 ); ///< 이보다 오래된 커맨드 이력은 판정에 쓰지 않는다

        struct BufferedActionItem
        {
            hashed_string _action{};
            RealCountdown _expiry{}; ///< 선입력이 남는 시간(입력 프레임의 실제 시간)
        };

        struct CommandHistoryEntry
        {
            hashed_string _action{};
            float32       _timestamp{ 0.0f };
        };

        RingBuffer<BufferedActionItem, kMaxBufferedActions> _listBufferedAction; ///< 가득 차면 가장 오래된 선입력을 덮는다
        RingBuffer<CommandHistoryEntry, kMaxCommandHistory> _listCommandHistory; ///< 가득 차면 가장 오래된 이력을 덮는다
        float32                                             _elapsedSeconds;
    };

    struct InputPressInstant;

    class GamepadDevice;
    class InputSubsystem;
    class XMLDocument;
    class XMLNode;

    /**
     * @struct DebugActionState
     * @brief 디버깅과 온스크린 뷰어에 쓰는 실시간 액션 평가 상태입니다.
     */
    struct DebugActionState
    {
        hashed_string        _action;
        hashed_string        _layer;
        InputActionValueType _valueType{};
        ActionPhase          _phase{};
        float2               _value;
        float32              _heldSeconds{};
        bool                 _bTriggered{ false };
        bool                 _bDown{ false };
    };

    /** @brief 묶음 파일 하나의 에셋 id 와 글입니다(`InputMap::writeSourceText` 의 글 — `loadSourceTexts` 가 읽는다). */
    struct InputMapSourceText
    {
        string _assetPath;
        string _text;
    };

    /**
     * @class InputMap
     * @brief 액션, 레이어, 바인딩을 보관하고 매 프레임 평가하는 통합 액션 맵입니다.
     */
    class SW_API InputMap
    {
    public:
        using LayerDef                 = sw::LayerDef;
        using ActionCallbackDelegate   = Delegate<void()>;
        using Vector2DCallbackDelegate = Delegate<void( float2 )>;

        /** @brief 입력 맵 파일의 접미사입니다. 쿠킹하지 않고 팩에 그대로 담는다. */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".input.xml", AssetSuffixRole::Plain },
        };
        /** @brief 입력 맵 에셋 종류입니다(등록은 `InputMap.cpp` 의 `SW_ASSET_TYPE` 가 로더를 더한다). 입력 맵 창이 이 접미사 표로 문서를 가른다. */
        static constexpr AssetTypeDesc kAssetType{ "InputMap", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), {}, 0, {} };
        /** @brief `loadSources` 가 읽어 둔 묶음을 다시 썼는지(적중) 새로 읽었는지(실패) 세는 계측 칸의 이름입니다(`CacheStats`). */
        static constexpr const utf8* kSourceListCacheName = "InputMapSourceList";

        InputMap();

        // ------------------------------------------------------------------------------
        // 2) 로드와 수명 주기
        // ------------------------------------------------------------------------------
        /** @brief 액션, 레이어, 바인딩을 모두 비웁니다. */
        void clear();
        /** @brief 에셋 상대 경로에서 InputMap XML 을 로드합니다. 실패하면 맵은 부르기 전 그대로입니다. */
        [[nodiscard]] bool loadFromAsset( const AssetID& assetID );
        /**
         * @brief 이미 읽은 맵에 다른 InputMap XML 의 레이어와 액션을 더합니다(확장 모듈 · 게임 모드가 먼저 읽은 맵에 액션을 보탠다).
         * @details 맵 전체 값은 `virtualCursor` 하나이고, 앞 파일이 이미 적었으면 오류다.
         *          이미 있는 액션 이름, 이미 있는 레이어를 `<layers>` 에 다시 정의한 것, 같은 레이어에서 같은 발화 규칙의 같은 입력(키 · 수정 키 · 단추)을
         *          다른 액션이 이미 쓰는 바인딩은 오류다. 실패하면 맵이 일부만 더해진 채이므로 부른 쪽은 오류로 멈춘다.
         * @return 모두 더했으면 true 입니다.
         */
        [[nodiscard]] bool appendFromAsset( const AssetID& assetID );
        /**
         * @brief 맵 묶음을 차례로 읽습니다. 첫 파일은 빈 맵에 읽고(`loadFromAsset`) 나머지는 그 위에 쌓입니다. 파일 차례가 값의 뜻을 정하지 않습니다.
         * @details 뒤 파일은 차이를 적는다 — `<action>` 은 새 액션, `<override name>` 은 앞 파일 액션의 바인딩을 통째로 바꾸고(바인딩이 없으면 그 액션은 눌리지 않는다),
         *          `<remove name>` 은 그 액션을 지운다. 한 액션은 묶음에서 한 번만 덮거나 지울 수 있다 — 여러 파일이 덮으면 이기는 쪽이 읽는 순서에 달린다.
         *          맵 전체 값은 `virtualCursor` 하나이고 묶음의 어느 파일이든 한 번만 적는다. 시간 · 거리 문턱과 액션의 기본 레이어는 맵 파일이 정하지 않는다(`InputMapRootParams`).
         *          겹침 · 가상 커서 검사는 다 읽은 맵에 한 번 한다 — 앞 파일끼리의 겹침을 뒤 파일이 풀 수 있으므로 파일마다 보면 거짓 오류가 난다.
         *          언리얼 Enhanced Input 의 매핑 컨텍스트 쌓기 · 유니티 Action Asset 의 맵 켜기 · Godot 의 프로젝트 입력 맵과 견주어 레이어 쌓기로 정했다(규칙은 `docs/agents/DataInheritance.md` "입력 맵 묶음" 절).
         *          게임 인스턴스가 다시 설 때마다 같은 묶음으로 불린다. 읽은 파일이 모두 그대로면(`AssetReadDigest::isCurrent`) 다시 읽지 않고 지난번에 읽어 검사까지 마친
         *          정의를 베낀다(`LoadedSourceList`) — 재배치 · 콜백 · 프레임 상태가 붙기 전의 것이라 새로 읽은 맵과 같고, 액션 핸들의 세대도 새로 읽을 때처럼 오른다.
         * @return 모두 읽었고 겹침이 없으면 true 입니다. 실패하면 맵을 비운다(일부만 든 맵으로 게임을 띄우지 않는다).
         */
        [[nodiscard]] bool loadSources( const vector<AssetID>& listAsset );
        /**
         * @brief `writeSourceText` 로 만든 파일마다의 글을 묶음 차례로 읽습니다 — `loadSources` 과 같은 규칙이고 디스크를 보지 않는다.
         * @details 에디터 InputMap 패널이 묶음을 고칠 때의 되돌리기 글이다(파일마다 몫을 그대로 돌려야 저장이 같은 파일로 간다). 실패하면 맵을 비운다.
         */
        [[nodiscard]] bool loadSourceTexts( const vector<InputMapSourceText>& listSource );
        /** @brief 읽은 파일 수입니다(`loadFromAsset` 은 1, `loadSources` 은 묶음 길이, 파일에서 읽지 않은 맵은 0). */
        uint32 getSourceCount() const { return static_cast<uint32>( _def._listSource.size() ); }
        /** @brief 읽은 파일 @p sourceIndex 의 에셋 id 입니다. */
        const string& getSourceAssetPath( uint32 sourceIndex ) const { return _def._listSource[sourceIndex]._assetPath; }
        /** @brief 액션을 마지막으로 정한 파일 번호입니다(패널이 보이고 저장이 돌려보낸다). 없는 액션이면 없음입니다. */
        [[nodiscard]] optional<uint32> findActionSourceIndex( const hashed_string& action ) const;
        /** @brief 액션이 앞 파일의 것을 `<override>` 로 덮은 것이면 true 입니다. */
        bool isActionOverride( const hashed_string& action ) const;
        /**
         * @brief 읽은 파일 @p sourceIndex 의 몫을 그 파일 형식의 글로 만듭니다 — 그 파일이 정한 맵 전체 값 · 레이어 · 액션 · 덮기 · 지우기와, 뒤 파일이 덮거나 지운 그 파일의 원래 정의입니다.
         * @return 형식이 담지 못하는 바인딩이 있으면 false 입니다.
         */
        [[nodiscard]] bool writeSourceText( uint32 sourceIndex, string& outText ) const;
        /** @brief `writeSourceText` 의 글을 @p absPath 에 씁니다. 묶음을 고친 패널이 파일마다 원래 자리로 돌려보낼 때 씁니다. */
        [[nodiscard]] bool saveSourceToAsset( uint32 sourceIndex, const AbsolutePath& absPath ) const;
        /**
         * @brief 레이어, 액션, 현재 바인딩을 `loadFromAsset` 가 읽는 `<InputMap>` 정의로 씁니다(에디터 InputMap 패널의 저장).
         * @param absPath 쓸 디스크 경로입니다(에셋 id 는 부르는 쪽이 `AssetPaths::toDiskPath` 로 푼다).
         * @return 파일 형식으로 표현할 수 없는 바인딩(가상 조이스틱, 아무 키)이 있거나 쓰지 못하면 false 이며, 이때 파일은 건드리지 않습니다.
         * @details 플레이어의 키 리매핑은 여기에 저장하지 않는다. UserSettings 의 `keyBinding` 설정(사용자 파일)에 저장한다.
         */
        [[nodiscard]] bool saveToAsset( const AbsolutePath& absPath ) const;
        /** @brief `saveToAsset` 이 쓰는 글을 @p outText 에 만듭니다(에디터 InputMap 패널의 문서 되돌리기 글). 형식이 담지 못하는 바인딩이 있으면 false 입니다. */
        [[nodiscard]] bool saveToString( string& outText ) const;
        /**
         * @brief `saveToString` 의 글(맵 파일 하나 — `loadFromAsset` 과 같은 형식)을 읽습니다. 읽은 파일은 @p sourceAssetPath 하나다(묶음이 아니다).
         * @details 에디터 InputMap 패널의 되돌리기가 쓴다. 실패하면 맵은 부르기 전 그대로다(`loadFromAsset` 과 같다).
         */
        [[nodiscard]] bool loadFromDetachedText( string_view xmlText, string_view sourceAssetPath );
        /** @brief 한 프레임의 입력 상태를 평가하고 델리게이트를 디스패치합니다. */
        void update( float32 deltaSeconds );
        /**
         * @brief 이번 프레임의 액션 값을 따로 두고, 순간 값이 없는 장치 상태로 다시 평가합니다. 장치를 숨긴 뒤 `InputSubsystem::hideFrameEdges` 가 부릅니다.
         * @details 눌림 · 뗌 · 상대 이동(마우스 · 휠)은 사라지고 누르고 있는 값은 남습니다 — 1 배속의 다음 프레임이 보는 값이다.
         */
        void hideFrameEdges();
        /** @brief `hideFrameEdges` 가 따로 둔 액션 값을 되돌립니다(콜백은 다시 부르지 않는다). */
        void restoreFrameEdges();

        // ------------------------------------------------------------------------------
        // 3) 통합 바인딩 API: InputKey, 키, 패드, 마우스, 1D 합성, 2D 합성, 스틱, 조합 키
        // ------------------------------------------------------------------------------
        /** @brief 바인딩 없이 액션 이름과 값 타입만 등록합니다. 에디터에서 이름만 먼저 만들고 바인딩은 나중에 추가할 때 씁니다. */
        void createAction( const hashed_string& action, InputActionValueType valueType = InputActionValueType::Boolean );
        // 아래 bind* 는 레이어를 늘 받는다(빈 이름은 단언). 맵이 정하는 기본 레이어는 없다 — 언리얼 Enhanced Input 도 매핑은 늘 컨텍스트에 속한다.
        void bind( const hashed_string& action, InputKey slot, ActionTrigger trigger, const hashed_string& layer );
        void bind( const hashed_string& action, Key key, ActionTrigger trigger, const hashed_string& layer );
        void bind( const hashed_string& action, GamepadButton button, ActionTrigger trigger, const hashed_string& layer );
        void bind( const hashed_string& action, MouseButton mouse, ActionTrigger trigger, const hashed_string& layer );

        /**
         * @brief 1D 축 합성 바인딩입니다(negativeKey: -1.0, positiveKey: +1.0).
         * @param trigger 액션 발화(`wasActionTriggered`) 규칙입니다. 축 값(`getAxis1D`)은 trigger 와 관계없이 누르는 동안 읽힙니다.
         *                축을 매 프레임 읽을 때는 `Down`, 누를 때마다 한 칸씩 넘길 때(무기 교체)는 `Pressed` 를 씁니다.
         */
        void bindAxis1DComposite( const hashed_string& action, Key negativeKey, Key positiveKey, const hashed_string& layer,
                                  ActionTrigger trigger = ActionTrigger::Down );
        /**
         * @brief 위와 같지만 슬롯 둘을 받습니다. 게임패드 버튼 둘(D 패드 위, 아래로 확대)처럼 키가 아닌 장치도 한 축으로 묶을 수 있습니다.
         * @details 두 슬롯이 같은 장치여야 저장된다(`<axis1d source="Gamepad">`). 언리얼 Enhanced Input 의 Axis1D 액션에 버튼 둘(한쪽 Negate)을 매핑하는 것에 해당한다.
         */
        void    bindAxis1DComposite( const hashed_string& action, InputKey negativeSlot, InputKey positiveSlot, const hashed_string& layer,
                                     ActionTrigger trigger = ActionTrigger::Down );
        float32 getAxis1D( const hashed_string& action ) const;

        /** @brief 2D 이동 축 바인딩을 등록합니다(키보드 4방향 합성). */
        void bindVector2D( const hashed_string& action, Key up, Key down, Key left, Key right, float32 deadzone, const hashed_string& layer );
        /** @brief 게임패드 아날로그 스틱 2D 이동 축 바인딩을 등록합니다(데드존, 바깥 데드존, 응답 곡선 가속). */
        /**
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
        void   bindVirtualJoystick2D( const hashed_string& action, MouseButton activationButton, float32 radius, float32 deadzone, const hashed_string& layer, float32 outerDeadzone = 1.0f );
        float2 getVector2D( const hashed_string& action ) const;

        /** @brief 조합 키(Chord) 바인딩을 등록합니다(예: Ctrl + F7, Shift + W). */
        void bindChord( const hashed_string& action, Key modifierKey, Key triggerKey, ActionTrigger trigger, const hashed_string& layer );
        /**
         * @brief 수정 키 마스크 + 키 바인딩을 등록합니다(예: Ctrl + Shift + S).
         * @details 수정 키는 정확히 그 조합이어야 한다 — 마스크에 없는 수정 키(Ctrl · Shift · Alt · Super)가 눌려 있으면 발화하지 않는다.
         *          요구한 키만 보면 Ctrl+Shift+Z 가 Ctrl+Z 도 함께 발화시킨다. 방아쇠 키 자신이 수정 키면 그 수정 키는 비교에서 뺀다.
         */
        void bindShortcut( const hashed_string& action, Key key, uint8 modifierMask, ActionTrigger trigger, const hashed_string& layer );
        void bindAnyKey( const hashed_string& action, const hashed_string& layer );

        bool isChordDown( const hashed_string& action ) const;
        bool wasChordTriggered( const hashed_string& action ) const;

        // ------------------------------------------------------------------------------
        // 3.1) 이벤트 기반 델리게이트 바인딩 — 돌려받은 구독이 사라지면 떨어진다(언리얼 Enhanced Input `BindAction` 의 핸들 자리를 소유 구독으로).
        //      액션 이름이 비었거나 델리게이트가 비었으면 빈 구독이다.
        // ------------------------------------------------------------------------------
        /** @brief 액션이 발화한(`Triggered`) 프레임마다 부를 델리게이트를 겁니다. 방아쇠 조건은 바인딩(`ActionTrigger`)이 정한다. */
        [[nodiscard]] Subscription bindActionCallback( const hashed_string& action, const ActionCallbackDelegate& callback );
        /** @brief 액션이 @p phase 에 있는 프레임마다 부를 델리게이트를 겁니다. */
        [[nodiscard]] Subscription bindPhaseCallback( const hashed_string& action, ActionPhase phase, const ActionCallbackDelegate& callback );
        /** @brief 2D 값이 0 이 아닌 프레임과 놓인 프레임에 부를 델리게이트를 겁니다. */
        [[nodiscard]] Subscription bindVector2DCallback( const hashed_string& action, const Vector2DCallbackDelegate& callback );

        // ------------------------------------------------------------------------------
        // 4) LIFO 컨텍스트 스택, 모달/비모달 제어
        // ------------------------------------------------------------------------------
        void registerLayer( const hashed_string& name, int32 priority = 0, bool bEnabled = true, bool bBlockLower = false, bool bAlwaysOn = false );
        void setLayerEnabled( const hashed_string& layer, bool bEnabled );
        /**
         * @brief 레이어를 스택에 넣어 켭니다. 돌려준 구독이 넣은 쪽의 것이며, 풀리면 그 칸만 빠집니다(언리얼 Enhanced Input 의 Add/RemoveMappingContext).
         * @details 같은 레이어를 여럿이 넣으면 칸도 여럿이다 — 한쪽이 빼도 남은 칸이 켜 둔다. 켬은 칸이 소유하므로(파일의 `enabled` 는 바꾸지 않는다) 빈 스택이 push 로 켠 레이어를 살려 두지 않는다.
         *          없는 레이어는 빈 레이어로 만든다. 맵을 다시 읽어도 칸은 남는다(넣은 쪽이 아직 살아 있다).
         * @param bBlockLower true 면 막는 칸이다. 막는 칸은 넣은 순서와 무관하게 막지 않는 칸 위에 선다 — 컷씬이 막는 동안 다시 빙의한 폰 · 미니게임이 레이어를 넣어도 막힌 채다
         *                    (언리얼의 이동 · 시선 무시가 매핑 문맥 스택과 따로인 것과 같다). 늘 켜지는 레이어(alwaysOn)는 막지 않는다.
         */
        [[nodiscard]] Subscription pushLayer( const hashed_string& layer, bool bBlockLower = false );
        /** @brief 레이어를 스택에 넣지 않고 켜 둡니다(늘 켜지는 덧층 — 컷씬 건너뛰기). 돌려준 구독이 풀리면 끕니다(파일 · 다른 쪽이 켠 것은 남는다). */
        [[nodiscard]] Subscription enableLayer( const hashed_string& layer );
        /** @brief 지금 LIFO 스택 맨 위 레이어 이름을 반환합니다. 스택이 비었으면 빈 이름입니다. */
        string_view getCurrentTopLayer() const;
        /** @brief LIFO 레이어 스택의 이름들입니다(아래부터). */
        void collectLayerStack( vector<hashed_string>& outListLayer ) const;
        /** @brief 스택 칸마다의 `pushLayer` 요청 id 입니다(`collectLayerStack` 과 같은 순서). 같은 이름을 여럿이 밀 수 있어, 게임 기능 범위의 해제 검사는 누가 민 칸인지를 이 값으로 가린다. */
        void collectLayerRequestIDs( vector<uint64>& outListRequestID ) const;
        /** @brief 스택 · `enableLayer` 와 무관하게 켜진(파일 · `setLayerEnabled`) 레이어 이름들입니다(등록 순서, 항상 켜짐 포함). 게임 기능 범위의 해제 검사가 "스택에는 없는데 켜진 레이어"를 찾는다. */
        void collectEnabledLayers( vector<hashed_string>& outListLayer ) const;
        /** @brief @p layer 와 늘 켜지는 레이어만 켭니다(파일의 켬 — 스택에 넣은 칸은 건드리지 않는다). */
        void enableOnlyLayer( const hashed_string& layer );

        // ------------------------------------------------------------------------------
        // 5) 감도, 축 반전, 데드존 모드, 접근성 설정
        // ------------------------------------------------------------------------------
        /** @brief 플레이어 설정(감도 · 축 반전 · 데드존 · 대각선 정규화 · 토글 액션)입니다. `clear` 나 맵 다시 읽기를 해도 남습니다. 다른 맵의 설정을 함께 쓰면 그 설정입니다. */
        const InputAccessibilitySettings& getAccessibilitySettings() const { return _pAccessibilitySource != nullptr ? _pAccessibilitySource->getAccessibilitySettings() : _accessibility; }
        /** @brief 이 맵의 플레이어 설정을 고칩니다(설정 화면). 다른 맵의 설정을 함께 쓰는 맵은 고칠 것이 없으므로 부르지 않습니다. */
        InputAccessibilitySettings& getMutableAccessibilitySettings()
        {
            SW_ASSERT( _pAccessibilitySource == nullptr );
            return _accessibility;
        }
        /** @brief @p source 의 플레이어 설정을 함께 읽습니다(로컬 멀티의 다른 사용자 · 포토 모드 — 실행 중 바뀐 감도 · 반전도 바로 듣는다). @p source 는 이 맵보다 오래 살아야 합니다. */
        void shareAccessibilitySettings( const InputMap& source ) { _pAccessibilitySource = &source; }

        /** @brief 토글 액션(`InputAccessibilitySettings::setToggleAction`)이 지금 켜져 있는지입니다. 누를 때마다 뒤집히고, 토글에서 빠지면 꺼집니다. */
        bool isActionToggled( const hashed_string& action ) const;

        void setBaseActionSuppressedOnChord( bool bSuppress ) { _bSuppressBaseActionOnChord = bSuppress ? SW_TRUE : SW_FALSE; }
        bool isBaseActionSuppressedOnChord() const { return _bSuppressBaseActionOnChord == SW_TRUE; }

        // ------------------------------------------------------------------------------
        // 6) 액션 선입력 버퍼링, 격투 커맨드 판정 — 트리거된 액션은 `update` 가 이력에 남긴다
        // ------------------------------------------------------------------------------
        InputActionBuffer&       getActionBuffer() { return _actionBuffer; }
        const InputActionBuffer& getActionBuffer() const { return _actionBuffer; }

        // ------------------------------------------------------------------------------
        // 7) 게임 안 키 리매핑 — UI 글리프는 `InputGlyphResolver` 가 맡는다
        // ------------------------------------------------------------------------------
        /**
         * @brief 런타임에 액션의 키 바인딩을 바꿉니다. 바인딩 종류는 그대로이며, Chord 는 방아쇠만 바뀌고 수식 키는 남습니다.
         * @details 키 하나로 바꿀 수 없는 종류(합성 축, 스틱 등)면 바꾸지 않고 경고를 남긴 뒤 false 를 반환한다(`BindingTypes::findRebindSlotIndex`).
         *          단일 키로 바꿔 버리면 에디터에서 `Ctrl+S` 를 다시 잡을 때 수식 키가, A/D 축을 다시 잡을 때 축이 사라지기 때문이다.
         *          가상 커서가 마우스로 바꾸는 패드 버튼으로 바꾸려 해도 거절한다(맵 읽기와 같은 검사, `reportVirtualCursorConflict`).
         */
        [[nodiscard]] bool rebindKey( const hashed_string& action, Key newKey, uint32 bindIndex = 0 );
        [[nodiscard]] bool rebindSlot( const hashed_string& action, InputKey slot, uint32 bindIndex = 0 );
        [[nodiscard]] bool rebindWithResolution( const hashed_string& action, InputKey newSlot, ConflictResolution strategy = ConflictResolution::Swap, uint32 bindIndex = 0 );
        /**
         * @brief 키보드 바인딩 @p bindIndex 를 키 + 수정 키 마스크로 바꿉니다(단축키 재배치 — 수정 키도 바꾼다). 마스크가 0 이면 단일 키, 아니면 단축키가 됩니다.
         * @details 키보드의 단일 키 · 단축키 바인딩만 바꾼다. `rebindSlot` 은 방아쇠 키만 바꿔 Ctrl+D 를 Ctrl+Shift+D 로 옮길 수 없다.
         * @return 액션 · 바인딩이 없거나, 키보드 단일 키 · 단축키가 아니거나, 키가 없거나 모르는 수정 키 비트면 false 입니다.
         */
        [[nodiscard]] bool rebindKeyShortcut( const hashed_string& action, uint32 bindIndex, Key key, uint8 modifierMask );
        /**
         * @brief @p action 의 바인딩 @p bindIndex 를 키 + 수정 키로 바꾸고, 그 입력을 가진 @p otherAction 의 바인딩에는 @p action 의 옛 입력을 줍니다.
         * @details 겹침은 상대의 모든 바인딩에서 찾으므로 맞바꾸기도 겹친 그 바인딩을 고친다(첫 바인딩을 고치면 바꾼 뒤에도 겹쳐 한 번 눌러 둘 다 발화한다).
         * @return 상대에게 그 입력이 없거나 어느 쪽이든 바꿀 수 없으면 false 이고 아무것도 바뀌지 않습니다.
         */
        [[nodiscard]] bool swapKeyShortcut( const hashed_string& action, uint32 bindIndex, const hashed_string& otherAction, Key key, uint8 modifierMask );
        /** @brief 처음 등록한 기본 바인딩(`resetActionToDefault` 가 되돌리는 대상)입니다. 없으면 nullptr 입니다. */
        const ActionBinding* getDefaultBinding( const hashed_string& action, uint32 bindIndex ) const;
        /**
         * @brief 액션의 바인딩 하나라도 기본 바인딩과 다르면(플레이어가 다시 묶었으면) true 입니다. 액션이 없으면 false 입니다.
         * @details 사용자 바인딩 저장(`InputRemapSerializer::save`)과 에디터의 "바뀐 단축키" 표시가 이 판정 하나를 쓴다.
         */
        bool isActionRemapped( const hashed_string& action ) const;
        /**
         * @brief 바인딩 @p bindIndex 와 같은 레이어 · 같은 발화 규칙 · 같은 입력(키 · 수정 키 · 단추)을 다른 액션이 쓰면 그 이름을 @p outOtherAction 에 담고 true 입니다.
         * @details 한 번 눌러 둘이 발화하는 겹침이다. 맵 더하기(`appendFromAsset`)와 재배치 창이 같은 검사를 쓴다.
         */
        [[nodiscard]] bool findSameLayerInputConflict( const hashed_string& action, uint32 bindIndex, hashed_string& outOtherAction ) const;
        /**
         * @brief 바인딩 @p bindIndex 가 리바인딩으로 바꾸는 슬롯(`BindingTypes::findRebindSlotIndex`)의 현재 키를 반환합니다.
         * @return 액션이나 바인딩이 없거나 키 하나로 바꿀 수 없는 종류면 false 입니다.
         */
        [[nodiscard]] bool findRebindSlot( const hashed_string& action, uint32 bindIndex, InputKey& outSlot ) const;
        /** @brief 위와 같지만 처음 등록한 기본 바인딩(`resetActionToDefault` 가 되돌리는 대상)의 키를 반환합니다. */
        [[nodiscard]] bool findDefaultRebindSlot( const hashed_string& action, uint32 bindIndex, InputKey& outSlot ) const;
        /** @brief 바인딩 @p bindIndex 가 속한 레이어 이름을 반환합니다. 없으면 빈 이름입니다. */
        hashed_string findBindingLayer( const hashed_string& action, uint32 bindIndex ) const;
        /** @brief @p layer 와 함께 발화할 수 있는 레이어(`canLayersFireTogether`)에서 다른 액션이 이미 그 슬롯을 점유하고 있는지 검사합니다. */
        bool hasBindingConflict( const InputKey& slot, const hashed_string& layer, string& outConflictingAction ) const;
        /** @brief 지정 액션의 바인딩을 처음 등록한 기본 바인딩으로 되돌립니다. */
        bool resetActionToDefault( const hashed_string& action );
        /** @brief 모든 액션의 바인딩을 기본값으로 한꺼번에 되돌립니다. 플레이어 리매핑 파일의 쓰기 · 읽기는 `InputRemapSerializer` 가 맡는다. */
        void resetAllBindingsToDefault();

        // ------------------------------------------------------------------------------
        // 8) 입력 장치 연결, 임계값, 디버그
        // ------------------------------------------------------------------------------
        void setInputSubsystem( InputSubsystem* pInput ) { _pInput = pInput; }
        /**
         * @brief 이 맵이 입력 사용자 한 명의 장치만 읽게 합니다(로컬 멀티 — `InputSubsystem::openLocalUsers`). 없음이면 모든 장치를 읽습니다(혼자 하는 게임의 기본).
         * @details 바인딩의 패드 번호 0("내 패드")은 짝지은 패드로 읽는다 — 사용자마다 맵 파일을 따로 두지 않는다(유니티 `InputUser.AssociateActionsWithUser` 가 장치로 거르는 자리).
         *          사용자의 것이 아닌 장치의 바인딩은 "안 눌림" 이다. `AnyKey` 바인딩은 사용자를 가리지 않는다("아무 키나 눌러 시작").
         */
        void setUserDevices( const optional<InputUserDevices>& devices ) { _userDevices = devices; }
        /**
         * @brief true 면 이 맵은 키보드 포커스(`InputSubsystem::claimKeyboardFocus`)와 상관없이 키를 읽습니다. 기본은 false 이며 게임 쪽 맵이 이 값을 씁니다.
         * @details 디버그 키 맵(개발 콘솔, 리로드 단축키)만 켠다. 콘솔이 키보드를 가진 동안에도 닫는 키와 편집 키를 받아야 하기 때문이다.
         *          패드도 같다 — 콘솔이 열린 동안 게임 맵은 패드 바인딩을 "안 눌림" 으로 보고(`InputSubsystem::isGamepadControlVisibleToGame`), 이 맵은 장치 상태를 그대로 읽는다.
         *          단, 키보드 포커스가 도구(`InputKeyboardFocus::Tool`)인 동안은 이 맵도 키를 보지 않는다 — 에디터 패널에 친 글자가 셸 · UI 맵의 키(콘솔 여는 `~`, UI 확인 Enter)가 되지 않게.
         *          도구 자신의 맵만 `setToolKeyboardReader( true )` 로 그 키를 읽는다.
         */
        void setKeyboardFocusIgnored( bool bIgnored ) { _bKeyboardFocusIgnored = bIgnored ? SW_TRUE : SW_FALSE; }
        bool isKeyboardFocusIgnored() const { return _bKeyboardFocusIgnored == SW_TRUE; }
        /** @brief true 면 키보드 포커스가 도구(`InputKeyboardFocus::Tool`)인 동안에도 키를 읽습니다(에디터 입력 맵). */
        void setToolKeyboardReader( bool bReads ) { _bReadsToolKeyboard = bReads ? SW_TRUE : SW_FALSE; }
        bool isToolKeyboardReader() const { return _bReadsToolKeyboard == SW_TRUE; }
        /**
         * @brief true 면 키보드 포커스를 무시하는 맵(`setKeyboardFocusIgnored`)이 도구 포커스 동안에도 Ctrl · Alt 단축키 바인딩은 읽습니다(셸 디버그 키 맵의 리로드 단축키).
         * @details 도구 포커스가 가리는 것은 패널에 친 글자다. Ctrl · Alt 조합은 글자가 아니어서 에디터가 키보드를 쥔 편집 모드에서도 Ctrl+F8 이 발동해야 한다.
         *          맨 키(콘솔 여는 `~`)와 Shift 조합은 그대로 가린다. 언리얼 Slate 도 글 상자가 처리하지 않은 조합 키를 전역 명령 목록으로 올려 보낸다.
         *          에디터 맵에 같은 조합이 있으면 둘이 함께 발동하므로 셸 맵의 조합은 에디터 맵과 겹치지 않게 둔다.
         */
        void setToolShortcutReader( bool bReads ) { _bReadsToolShortcut = bReads ? SW_TRUE : SW_FALSE; }
        bool isToolShortcutReader() const { return _bReadsToolShortcut == SW_TRUE; }
        /** @brief 지금 켜는 가상 커서입니다 — 맵 전체 값이 없으면 발화하는 레이어가 적은 값입니다. `InputSubsystem` 가 매 프레임 읽어 켜고 끕니다. */
        InputMapVirtualCursor getVirtualCursorStick() const;
        void                  setVirtualCursorStick( InputMapVirtualCursor stick ) { _def._virtualCursorStick = stick; }
        /** @brief 붙은 입력 서비스입니다. 판정 문턱은 맵이 아니라 그 서비스의 것이다(`InputSubsystem::getTriggerRules`). */
        InputSubsystem* getInputSubsystem() const { return _pInput; }

        /** @brief 실시간 액션 평가 상태를 덤프합니다(HUD, 에디터 인스펙터용). */
        void getDebugActionStates( vector<DebugActionState>& outListState ) const;

        // ------------------------------------------------------------------------------
        // 9) 조회와 프레임 상태(통합 쿼리와 O(1) ActionHandle 핫패스)
        // ------------------------------------------------------------------------------
        ActionHandle getActionHandle( const hashed_string& action ) const;

        bool hasLayer( const hashed_string& layer ) const;
        /** @brief 바인딩이 바뀔 때마다(묶기 · 재배치 · 되돌리기 · 다시 읽기) 오르는 번호입니다. 글리프를 보이는 화면이 바뀌었는지 봅니다. */
        uint32 getBindingRevision() const { return _bindingRevision; }
        bool   isLayerEnabled( const hashed_string& layer ) const;
        /**
         * @brief 레이어 @p listLayer 를 함께 켜도(스택에 쌓아도) 되는지 봅니다 — 그 가운데 하나가 켜는 가상 커서의 스틱 · 버튼을 다른 레이어(늘 켜진 레이어 포함)가 액션에 묶었으면 모두 알리고 false 입니다.
         * @details 맵 읽기는 지금 켜진 레이어만 본다 — 함께 켤 묶음은 그것을 정한 데이터(미니게임 정의)가 읽힐 때 이것으로 본다. 모르는 레이어 이름은 보지 않는다(켤 때 거절된다).
         */
        [[nodiscard]] bool canStackLayers( const vector<hashed_string>& listLayer, string_view sourceName ) const;
        /**
         * @brief 두 레이어의 바인딩이 한 번의 누름에 함께 발화할 수 있으면 true 입니다 — 같은 레이어이거나, 둘 다 지금 켜져 있습니다.
         * @details 묶음의 레이어는 파일의 겹침을 나누려고 있어서 게임에서는 함께 켜져 있다. 그래서 플레이어 재배치의 겹침은 같은 레이어만 보면 놓친다(Interact 를 W 로 옮기면 이동과 함께 돈다).
         */
        bool                         canLayersFireTogether( const hashed_string& layerA, const hashed_string& layerB ) const;
        int32                        getLayerPriority( const hashed_string& layer ) const;
        const vector<hashed_string>& getLayerNames() const { return _def._listLayerName; }
        bool                         hasAction( const hashed_string& action ) const;
        /**
         * @brief @p listAction 의 이름이 모두 비어 있지 않고 이 맵에 있으면 true 입니다. 판을 시작하는 곳(`startGame`)이 컴포넌트 PROPERTY 로 받은 액션 이름을 한 번에 확인합니다.
         * @details 빈 이름 · 없는 이름은 하나씩 @p ownerName 과 함께 오류로 남긴다(하나에서 멈추지 않고 모두 알린다). 이름도 정의도 데이터라 철자가 어긋나도 컴파일러가 잡지 못해서다.
         */
        [[nodiscard]] bool hasAllActions( std::initializer_list<const hashed_string*> listAction, string_view ownerName ) const;
        /** @brief 목록 PROPERTY(`vector<hashed_string>`)판입니다. @p expectedCount 와 길이가 다르면 그것도 오류입니다. */
        [[nodiscard]] bool           hasAllActions( const vector<hashed_string>& listAction, size_t expectedCount, string_view ownerName ) const;
        const vector<hashed_string>& getActionNames() const { return _def._listActionName; }
        ActionTrigger                getBindingTrigger( const hashed_string& action, uint32 bindIndex ) const;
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
        /** @brief 바인딩 @p bindIndex 를 이미 있는 레이어 @p layer 로 옮깁니다. 기본 바인딩에도 같이 적습니다. 액션 · 바인딩 · 레이어가 없으면 false 입니다. */
        [[nodiscard]] bool setBindingLayer( const hashed_string& action, uint32 bindIndex, const hashed_string& layer );
        /**
         * @brief 바인딩 @p bindIndex 를 지웁니다. 뒤 바인딩의 번호가 당겨집니다. 없으면 false 입니다.
         * @details 맵 정의를 고치는 일이라 기본 바인딩도 함께 지운다(`commitBinding` 의 짝). 키만 비우면 파일이 이름 붙이지 못하는 `Unknown` 코드가 저장되어 다음 읽기가 맵 전체를 거절한다.
         */
        [[nodiscard]] bool removeBinding( const hashed_string& action, uint32 bindIndex );
        /**
         * @brief 액션을 지웁니다. 없으면 false 입니다.
         * @details 저장소 칸은 번호가 안정되도록 빈 채로 남기고 세대를 올린다 — 들고 있던 `ActionHandle` 은 무효가 되고, 같은 이름을 다시 만들면 새 칸을 쓴다.
         */
        [[nodiscard]] bool   removeAction( const hashed_string& action );
        uint32               getBindingCount( const hashed_string& action ) const;
        const ActionBinding* getBinding( const hashed_string& action, uint32 bindIndex ) const;
        /**
         * @brief @p action 의 바인딩 가운데 @p pAccept 가 받고 장치가 @p device 인(비면 아무 장치) 첫 것입니다(맵 파일의 바인딩 순서). 없으면 nullptr 입니다.
         * @details 자동화의 액션 단계가 누를 바인딩을 이 규칙으로 고르고, 시나리오 녹화가 같은 규칙의 역으로 액션을 찾는다(두 곳이 규칙을 따로 들었다).
         */
        const ActionBinding* findFirstBinding( const hashed_string& action, bool ( ActionBinding::*pAccept )() const, optional<InputDeviceType> device ) const;

        bool wasActionTriggered( const hashed_string& action ) const;
        bool wasActionTriggered( ActionHandle handle ) const;

        bool isActionDown( const hashed_string& action ) const;
        bool isActionDown( ActionHandle handle ) const;

        bool wasActionPressed( const hashed_string& action ) const;
        bool wasActionPressed( ActionHandle handle ) const;
        /**
         * @brief 이번 프레임에 액션이 눌린 순간입니다(서브틱 입력 — CS2 처럼 클릭한 순간의 시선으로 쏠 때 쓴다). 이번 프레임에 눌리지 않았으면 false 입니다.
         * @details 바인딩마다 그 바인딩이 완성된 순간(코드 · 조합이면 마지막으로 눌린 컨트롤)을 보고, 여러 바인딩이 함께 눌렸으면 가장 이른 것이다.
         *          아날로그 축의 임계처럼 누름 이벤트가 없는 바인딩만 눌렸으면 false 이다 — 그 순간을 모른다(지어내지 않는다).
         */
        [[nodiscard]] bool tryGetActionPressInstant( ActionHandle handle, InputPressInstant& outInstant ) const;

        bool wasActionReleased( const hashed_string& action ) const;
        bool wasActionReleased( ActionHandle handle ) const;

        float32 getActionHeldSeconds( const hashed_string& action ) const;
        float32 getActionHeldSeconds( ActionHandle handle ) const;

        float2 getVector2D( ActionHandle handle ) const;

        ActionPhase getActionPhase( const hashed_string& action ) const;
        ActionPhase getActionPhase( ActionHandle handle ) const;

    private:
        /** @brief 입력을 읽는 눈입니다. 게임이 보는 값과 장치 값은 개발 콘솔 · 포커스 · 캡처가 가린 키에서 달라진다. */
        ENUM()
        enum class SlotRead : uint8
        {
            Game,   ///< 게임이 보는 값. 콘솔이 쥔 키는 "안 눌림" 이다(`isSlotHiddenByConsole`).
            Device, ///< 가림과 상관없는 장치 값. 바인딩이 "보이게 되는 순간" 이미 눌려 있었는지 추적하는 데만 쓴다.
        };

        /** @brief 액션 하나의 정의입니다 — 맵 파일 · 리바인드 · 패널 편집이 정하고 프레임은 바꾸지 않는다(언리얼 `UInputAction` + 매핑 컨텍스트의 몫). 바인딩은 `ActionEntry::_listBinding` 이다. */
        struct ActionDef
        {
            InputActionValueType   _valueType;
            uint32                 _sourceIndex;   ///< 이 액션을 정한 묶음 파일 번호(`MapDef::_listSource`)
            uint8                  _bOverride : 1; ///< 앞 파일의 액션을 `<override>` 로 덮은 것이다
            [[maybe_unused]] uint8 _reserved  : 7;

            ActionDef()
                : _valueType{ InputActionValueType::Boolean }
                , _sourceIndex{ 0 }
                , _bOverride{ SW_FALSE }
                , _reserved{ 0 }
            {
            }
        };

        /** @brief 액션 하나의 프레임 상태입니다 — `update` 가 매 프레임 바꾼다(언리얼 `FInputActionInstance` 의 몫). 바인딩마다의 상태는 `BindingEntry::_state` 다. */
        struct ActionFrameState
        {
            float2                 _currentValue;
            float32                _heldSeconds;
            ActionPhase            _currentPhase;
            uint8                  _bDown        : 1;
            uint8                  _bPressed     : 1;
            uint8                  _bReleased    : 1;
            uint8                  _bTriggered   : 1;
            uint8                  _bToggleState : 1; ///< 토글 액션의 켜짐. 토글 여부는 `InputAccessibilitySettings` 가 가진다(맵을 다시 읽어도 남게)
            [[maybe_unused]] uint8 _reserved     : 3;

            ActionFrameState()
                : _currentValue{ 0.0f, 0.0f }
                , _heldSeconds{ 0.0f }
                , _currentPhase{ ActionPhase::None }
                , _bDown{ SW_FALSE }
                , _bPressed{ SW_FALSE }
                , _bReleased{ SW_FALSE }
                , _bTriggered{ SW_FALSE }
                , _bToggleState{ SW_FALSE }
                , _reserved{ 0 }
            {
            }
        };

        /**
         * @brief 바인딩 하나입니다 — 현재 값, `resetActionToDefault` 가 되돌리는 기본 값, `update` 가 바꾸는 프레임 상태.
         * @details 셋을 한 원소에 두어 번호가 어긋날 수 없다(목록 셋으로 두면 넣기 · 지우기마다 셋을 손으로 맞춰야 한다).
         */
        struct BindingEntry
        {
            ActionBinding     _binding;        ///< 지금 쓰는 바인딩(플레이어 재배치가 바꾼다)
            ActionBinding     _defaultBinding; ///< 맵 정의의 바인딩(정의 편집 `setBinding*` 은 둘 다 바꾼다)
            InputBindingState _state;
        };

        /** @brief 액션 저장소의 칸 하나입니다 — 정의와 바인딩, 프레임 상태, 구독, 핸들 세대. */
        struct ActionEntry
        {
            ActionDef               _definition;
            vector<BindingEntry>    _listBinding;
            ActionFrameState        _state;
            ActionFrameState        _hiddenState; ///< `hideFrameEdges` 가 따로 둔 값(칸 안에 두어 액션이 늘고 줄어도 어긋나지 않는다)
            static constexpr size_t kPhaseCount = static_cast<size_t>( ActionPhase::Canceled ) + 1;

            MulticastDelegate<void()> _onTriggered; ///< `bindActionCallback`
            /** @brief `bindPhaseCallback` 의 단계별 목록입니다(`ActionPhase` 번호). 단계를 거르는 람다로 감싸면 콜백 델리게이트를 캡처해 인라인 버퍼를 넘는다. */
            array<MulticastDelegate<void()>, kPhaseCount> _arrOnPhase;
            MulticastDelegate<void( float2 )>             _onVector2D; ///< `bindVector2DCallback`
            uint32                                        _handleIndex;
            uint32                                        _generation;

            ActionEntry()
                : _definition{}
                , _listBinding{}
                , _state{}
                , _hiddenState{}
                , _onTriggered{}
                , _arrOnPhase{}
                , _onVector2D{}
                , _handleIndex{ ActionHandle::kInvalidIndex }
                , _generation{ 1 }
            {
            }
        };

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

        const ActionEntry* getActionFromHandle( ActionHandle handle ) const;

        bool evaluateBindingDown( const ActionBinding& binding, float2& outValue, SlotRead read = SlotRead::Game ) const;
        /** @brief 단일 키 바인딩이 수정 키(Ctrl · Alt — 또는 같은 키의 Shift · Super 조합 바인딩이 지금 맞을 때)가 눌린 동안 물러나야 하는지 봅니다(`_bSuppressBaseActionOnChord`). */
        bool isBaseKeySuppressedByModifier( const ActionBinding& binding, SlotRead read ) const;
        /** @brief 게임패드 스틱 바인딩의 값을 데드존 · 응답 곡선 · 감도를 적용해 읽습니다. 연결이 없으면 false 입니다. */
        bool evaluateGamepadStick( const ActionBinding& binding, float2& outValue ) const;
        /** @brief 자이로 바인딩이 이번 프레임에 돈 각을 모드 · `hold` 버튼 · 감도를 적용해 읽습니다. */
        bool evaluateGamepadGyro( const ActionBinding& binding, float2& outValue ) const;
        /** @brief 패드 바인딩이 읽는 패드입니다(이 맵 사용자의 패드, 없으면 바인딩의 칸). 연결돼 있지 않으면 nullptr 입니다. */
        GamepadDevice* findBindingPad( const ActionBinding& binding ) const;
        /** @brief 가상 조이스틱 바인딩의 값을 읽습니다. 활성화 버튼을 처음 누른 지점이 앵커입니다. */
        bool evaluateVirtualJoystick( const ActionBinding& binding, float2& outValue, SlotRead read ) const;
        /** @brief 눌린 수정 키(Ctrl · Shift · Alt · Super)가 단축키 바인딩의 마스크와 정확히 같은지 봅니다. 방아쇠 키 자신이 수정 키면 그 키는 비교에서 뺍니다. */
        bool isShortcutModifierSetExact( const ActionBinding& binding, SlotRead read ) const;
        /**
         * @brief `loadFromAsset` 와 `appendFromAsset` 가 함께 쓰는 본문입니다. @p bAppend 면 맵을 비우지 않고 이미 있는 이름을 오류로 봅니다.
         * @details 두 입구가 각자 읽으면 레이어 · 액션 읽기 규칙이 둘로 갈라진다. @p bCheckConflicts 가 거짓이면 겹침 · 가상 커서 검사를 부른 쪽이 다 읽은 뒤에 한다(`loadSources`).
         */
        [[nodiscard]] bool loadDefinition( const AssetID& assetID, bool bAppend, bool bCheckConflicts );
        /**
         * @brief `loadDefinition` · `loadFromDetachedText` 의 본문입니다. 읽은 문서 @p doc 의 `<InputMap>` 을 받습니다(@p absPath 는 오류에 적는 이름).
         * @details 첫 파일(@p bAppend 거짓)은 빈 정의에 읽고 실패하면 쓰던 정의를 돌려놓는다. 더하기는 쓰던 정의 위에 바로 읽는다(실패하면 부른 쪽이 멈춘다).
         */
        [[nodiscard]] bool loadDefinitionDocument( const XMLDocument& doc, string_view relativePath, string_view absPath, bool bAppend, bool bCheckConflicts );
        /** @brief `loadDefinitionDocument` 의 읽기 단계(맵 전체 값 → 레이어 → 액션 → 충돌 검사)입니다. 지금 `_def` 에 읽는다. */
        [[nodiscard]] bool readDefinitionRoot( const XMLNode& root, string_view relativePath, string_view absPath, bool bAppend, bool bCheckConflicts );
        /** @brief 정의(`_def`)를 갈아 끼운 뒤의 정리입니다. 바인딩 번호를 올리고 선입력 버퍼 · 시간을 비운다(`clear` · 다시 읽기). */
        void resetFrameState();
        /** @brief `loadSources` · `loadSourceTexts` 의 끝입니다 — 다 읽은 맵의 겹침을 보고, 실패면 알리고 맵을 비웁니다(@p sourceName 은 마지막 파일). */
        [[nodiscard]] bool finishSources( bool bValid, string_view sourceName );
        /** @brief `saveToAsset` · `saveToString` 의 본문입니다 — 맵 전체를 `<InputMap>` 문서로 채운다. 형식이 담지 못하는 바인딩이 있으면 false 입니다. */
        [[nodiscard]] bool fillMapDocument( XMLDocument& outDoc ) const;
        /** @brief `loadDefinition` 의 맵 전체 값(`virtualCursor`) 단계입니다. 깨졌거나 앞 파일이 이미 적었으면 false 입니다. */
        [[nodiscard]] bool readMapSettings( const XMLNode& root, ValidationContext& context, bool& outbVirtualCursorWritten );
        /** @brief `loadDefinition` 의 레이어 단계입니다. `<layers>` 블록의 레이어를 등록합니다. 깨진 값은 @p inoutbValid 를 내립니다. */
        void readLayerDefinitions( const XMLNode& root, ValidationContext& context, bool bAppend, bool& inoutbValid );
        /**
         * @brief `<layer>` 원소 하나를 스키마(`InputMapLayerParams`)로 읽어 등록합니다. @p pChildName 은 그 원소가 품을 수 있는 자식 이름입니다(`<layers>` 안은 nullptr, 맨 위는 `action`).
         * @details 맨 위 `<layer>` 는 이미 있는 레이어면 설정을 바꾸지 않고 액션만 담는다. 더하는 파일이 `<layers>` 로 있는 레이어를 다시 정의하면 오류다.
         */
        [[nodiscard]] bool readLayer( const XMLNode& layerNode, ValidationContext& context, bool bAppend, const utf8* pChildName, hashed_string& outName );
        /** @brief `loadDefinition` 의 액션 단계입니다. 최상위 `<layer>` 와 `<action>` 을 읽고 더한 액션 이름을 @p outListLoadedAction 에 모읍니다. */
        void readActionDefinitions( const XMLNode& root, ValidationContext& context, bool bAppend, vector<hashed_string>& outListLoadedAction, bool& inoutbValid );
        /** @brief 액션 @p action 의 바인딩 중 같은 레이어에서 같은 발화 규칙 · 같은 입력을 다른 액션이 이미 쓰는 것을 알리고 그 수를 반환합니다(`appendFromAsset`). */
        [[nodiscard]] uint32 countSameLayerInputConflicts( string_view sourceName, const hashed_string& action ) const;
        /** @brief 맵 전체의 같은 레이어 겹침을 짝마다 한 번 알리고 그 수를 반환합니다(`loadSources`). */
        [[nodiscard]] uint32 countAllSameLayerInputConflicts( string_view sourceName ) const;
        /** @brief 없는 액션을 조준 중 판정(자이로의 hold)에 적은 바인딩을 알리고 그 수를 반환합니다. */
        [[nodiscard]] uint32 countUnknownHoldActions( string_view sourceName ) const;
        /** @brief 차이 원소(`<override>` · `<remove>`)가 가리키는 액션을 찾습니다. 앞 파일에 없거나 이미 덮였거나 이 파일의 것이면 알리고 nullptr 입니다. */
        [[nodiscard]] ActionEntry* findDiffTarget( const XMLNode& node, const hashed_string& action, ValidationContext& context );
        /** @brief 지금 정의를 정의한 파일의 기록에 남깁니다(뒤 파일이 덮거나 지우기 직전). */
        void shadowActionDefinition( const ActionEntry& entry, const hashed_string& action );
        /** @brief `<override>` 하나를 읽습니다 — 앞 파일 액션의 바인딩을 이 원소의 것으로 바꿉니다. */
        void readOverride( const XMLNode& node, ValidationContext& context, vector<hashed_string>& outListLoadedAction, bool& inoutbValid );
        /** @brief `<remove>` 하나를 읽습니다 — 앞 파일의 액션을 지웁니다. */
        void readRemove( const XMLNode& node, ValidationContext& context, bool& inoutbValid );
        /** @brief 레이어 하나를 `<layer>` 원소로 씁니다. */
        void writeLayerDef( const XMLNode& layersNode, const hashed_string& layerName ) const;
        /** @brief `saveSourceToAsset` · `writeSourceText` 의 본문입니다. */
        [[nodiscard]] bool fillSourceDocument( uint32 sourceIndex, XMLDocument& outDoc ) const;

        /** @brief 한 프레임 동안 액션 하나의 바인딩들을 합산한 값입니다. */
        struct ActionFrameAccum
        {
            bool    _bAnyDown{ false };
            bool    _bAnyPressed{ false };
            bool    _bAnyReleased{ false };
            bool    _bAnyTriggered{ false };
            bool    _bAnyHoldReached{ false }; ///< 어떤 바인딩이든 자기 홀드 시간을 채웠는지입니다.
            float32 _maxHold{ 0.0f };
            float2  _totalValue{ 0.0f, 0.0f };
            float2  _relativeValue{ 0.0f, 0.0f }; ///< 마우스 이동량입니다. 묶지 않습니다.
        };
        /** @brief 바인딩 하나의 프레임 상태(눌림 · 홀드 · 연타)를 갱신하고 액션 합산에 더합니다. */
        void updateBinding( const ActionBinding& binding, InputBindingState& state, float32 deltaSeconds, const int2& mousePosition, ActionFrameAccum& accum ) const;
        /** @brief 이번 프레임 합산으로 ActionPhase 를 전이합니다. */
        static void advanceActionPhase( ActionEntry& actionEntry, bool bPreviousDown, bool bAnyHoldReached );
        /** @brief Triggered · Phase · 2D 벡터 델리게이트를 부릅니다. */
        static void dispatchActionCallbacks( ActionEntry& actionEntry, bool bPreviousDown );
        /**
         * @brief 새로 만드는 바인딩 상태입니다. 지금 장치가 눌려 있으면 `_bPhysicalDown` 을 미리 채워, 첫 `update` 에서 Pressed 가 아니라 Held 로 시작하게 합니다.
         * @details 바인딩 상태를 만드는 길(`commitBinding`, 리바인딩, 기본값 복원)은 모두 이 함수 하나를 거친다 — 빈 `InputBindingState{}` 를 직접 넣는 길이 남으면
         *          이미 눌린 키가 한 번 새 누름으로 읽힌다.
         */
        InputBindingState makeBindingState( const ActionBinding& binding ) const;
        /** @brief 바인딩 하나의 슬롯이 바뀐 뒤 그 상태를 새로 만듭니다. 다른 바인딩의 상태는 건드리지 않습니다. */
        void reseedBindingState( ActionEntry& entry, uint32 bindIndex ) const;
        /** @brief 액션의 바인딩 상태를 모두 새로 만듭니다(기본값 복원). */
        void rebuildBindingStates( ActionEntry& entry ) const;
        /** @brief 이 맵이 보는 키 하나의 눌림 상태입니다. `isKeyboardFocusIgnored` 면 장치 상태 그대로, 아니면 키보드 포커스를 따릅니다(`SlotRead::Device` 는 늘 장치 상태). */
        bool isKeyboardKeyDown( Key key, SlotRead read = SlotRead::Game ) const;
        bool wasKeyboardKeyPressed( Key key ) const;
        /** @brief 포커스를 무시하는 맵이 지금 키보드를 보지 않아야 하면 true 입니다 — 도구 포커스 동안 도구 맵이 아닌 맵(`setToolKeyboardReader`). */
        bool isToolKeyboardHidden() const;
        /** @brief 슬롯 하나의 눌림입니다. 키보드 슬롯은 `isKeyboardKeyDown` 과 같은 규칙을 따릅니다. */
        bool isSlotDown( const InputKey& slot, SlotRead read = SlotRead::Game ) const;
        /** @brief 이 맵의 사용자가 쓰는 슬롯입니다(`setUserDevices` — 패드는 짝지은 패드로 바꾼다). 사용자의 장치가 아니면 없음입니다. */
        optional<InputKey> findUserSlot( const InputKey& slot ) const;
        /** @brief 액션 하나가 비지 않았고 이 맵에 있는지 봅니다(`hasAllActions`). 아니면 오류를 남기고 false 입니다. */
        [[nodiscard]] bool hasActionChecked( const hashed_string& action, string_view ownerName ) const;
        /** @brief 이 맵의 사용자가 키보드 · 마우스를 쓰면 true 입니다. */
        bool usesKeyboardMouse() const { return _userDevices.has_value() == false || _userDevices->_bKeyboardMouse == SW_TRUE; }
        bool wasSlotPressed( const InputKey& slot, SlotRead read = SlotRead::Game ) const;
        /**
         * @brief 슬롯이 이 프레임에 눌려 있었는지입니다(`isSlotDown` 이거나 `wasSlotPressed`).
         * @details `isSlotDown` 만 보면 같은 프레임 안에서 Down 과 Up 이 모두 처리된 탭(매크로 주입, 초고속 입력, 가상 입력 hold=0)을 놓친다.
         *          그 프레임에는 "눌렸었다" 로 취급한다. 단일 키와 합성(axis1d, vector2d) 모두 같은 규칙이다.
         */
        bool isSlotHeldThisFrame( const InputKey& slot, SlotRead read = SlotRead::Game ) const;
        /** @brief 개발 콘솔이 입력을 쥐어 이 맵이 슬롯을 "안 눌림" 으로 봐야 하면 true 입니다(키보드와 패드 슬롯). 키보드 포커스를 무시하는 맵(디버그 키 맵, UI 맵)은 늘 false 입니다. */
        bool isSlotHiddenByConsole( const InputKey& slot ) const;
        /**
         * @brief 바인딩 값을 합쳐 액션 값을 계산합니다.
         * @details 축, 버튼, 스틱 몫(@p bounded)은 축 반전을 적용한 뒤 [-1, 1](또는 원)에 묶는다.
         *          마우스 이동량 몫(@p relative)은 묶지 않고 그대로 더한다. 이동량은 픽셀 단위 상대값이고, 반전은 바인딩 평가에서 이미 적용했기 때문이다.
         */
        float2 composeActionValue( const float2& bounded, const float2& relative ) const;
        bool   isBindingLayerActive( const ActionBinding& binding ) const;
        /**
         * @brief 활성 레이어의 코드(chord) 바인딩 중 수식 키가 눌려 있고 방아쇠 키가 조건을 만족하는 것이 있는지 봅니다.
         * @param bTriggerJustPressed true 면 방아쇠 키가 이번 프레임에 눌렸는지(`wasChordTriggered`), false 면 눌려 있는지(`isChordDown`)를 봅니다.
         * @details 두 질의(`wasChordTriggered`, `isChordDown`)는 방아쇠 키를 묻는 한 줄만 다르다.
         */
        bool         hasActiveChord( const hashed_string& action, bool bTriggerJustPressed ) const;
        void         ensureActionListed( const hashed_string& action );
        LayerDef&    ensureLayer( const hashed_string& name, int32 priority = 0, bool bEnabled = true, bool bBlockLower = false, bool bAlwaysOn = false );
        ActionEntry& getOrCreateAction( const hashed_string& action, InputActionValueType valueType = InputActionValueType::Boolean );
        /**
         * @brief 바인딩 하나를 만들 때 공통으로 거치는 앞부분입니다. 레이어를 보장하고 액션을 목록에 올린 뒤, 레이어 인덱스를 캐시한 빈 바인딩을 반환합니다.
         * @details 모든 `bind*` 가 이 함수와 `commitBinding` 을 거친다. 종류별 필드(슬롯, 데드존, 배율 등)는 이 함수를 부르는 쪽이 채운다.
         */
        ActionBinding beginBinding( const hashed_string& action, BindingType type, ActionTrigger trigger, const hashed_string& layer );
        /** @brief 바인딩을 현재 값 · 기본 값 · 새 상태로 든 원소(`BindingEntry`) 하나로 액션에 넣습니다. */
        void commitBinding( const hashed_string& action, InputActionValueType valueType, const ActionBinding& binding );
        /**
         * @brief 바인딩 하나의 속성을 @p edit 로 고칩니다. 현재 · 기본 두 값에 같이 쓰고, 상태를 다시 맞추고, 리비전을 올립니다.
         * @details 편집기의 속성 편집(`setBinding*`)은 맵 정의를 고치는 일이라 기본 값도 바뀌어야 한다. 하나라도 빠지면 `resetActionToDefault` 가 그 속성을 되돌린다.
         * @return 액션이나 바인딩이 없으면 false 입니다.
         */
        template <class TEdit>
        bool               editBinding( const hashed_string& action, uint32 bindIndex, TEdit&& edit );
        LayerDef*          findLayer( const hashed_string& name );
        const LayerDef*    findLayer( const hashed_string& name ) const;
        ActionEntry*       findAction( const hashed_string& action );
        const ActionEntry* findAction( const hashed_string& action ) const;

    private:
        /**
         * @brief 가상 커서(맵 전체 값 · 레이어 값)가 마우스로 바꾸는 스틱 · 패드 버튼(기본 설정의 A · B, 0 번 패드)을 따로 묶은 바인딩마다 알리고 그 수를 반환합니다.
         * @details 가상 커서가 꺼져 있으면 0 이다. 읽기(`loadFromAsset`)가 0 이 아니면 실패로 돌린다.
         */
        [[nodiscard]] uint32 countVirtualCursorConflicts( string_view sourceName ) const;
        /**
         * @brief 바인딩 하나가 가상 커서가 마우스로 바꾸는 스틱 · 패드 버튼을 묶는지 보고, 묶으면 알리고 true 를 반환합니다.
         * @details 맵 읽기(`countVirtualCursorConflicts`) · 리바인드 · 사용자 바인딩 읽기(`applyUserBindings`)가 같은 검사를 쓴다. 한쪽만 고치면 다른 길로 같은 충돌이 들어온다.
         */
        [[nodiscard]] bool reportVirtualCursorConflict( string_view sourceName, const hashed_string& action, const ActionBinding& binding ) const;
        /** @brief @p cursor 가 켜져 있을 때 바인딩 하나가 한 입력을 두 입력으로 만드는지 보고, 그러면 알리고 true 를 반환합니다. @p cursor 가 끔이면 false 입니다. */
        [[nodiscard]] static bool reportCursorBinding( InputMapVirtualCursor cursor, string_view sourceName, const hashed_string& action, const ActionBinding& binding );
        /** @brief 바인딩 하나와 함께 켜질 수 있는 가상 커서입니다 — 맵 전체 값이 없으면 그 바인딩의 레이어와 함께 발화하는 레이어(`canLayersFireTogether`)의 값입니다. */
        InputMapVirtualCursor findConflictingVirtualCursor( const hashed_string& layer ) const;
        /**
         * @brief @p source 에 읽은 사용자 바인딩으로 액션마다 현재 바인딩을 통째로 바꿉니다. 기본 바인딩은 그대로라 `resetActionToDefault` 가 되돌린다.
         * @details 이 맵에 없는 액션, 값 종류나 바인딩 수가 다른 액션, 이 맵에 없는 레이어나 가상 커서와 겹치는 바인딩을 가진 액션은 알리고 건너뛴다.
         *          에셋의 맵이 바뀌어 낡은 파일이 기동을 막지 않게 하고, 나머지 액션의 재배치는 남긴다.
         * @return 건너뛴 액션 수입니다.
         */
        uint32 applyUserBindings( const InputMap& source, string_view sourceName );
        /** @brief 액션의 현재 바인딩을 @p outListBinding 에 차례대로 담습니다(저장 · 덮인 정의 기록). */
        static void collectBindings( const ActionEntry& entry, vector<ActionBinding>& outListBinding );

    private:
        friend struct InputMapXML;          ///< `<action>` 원소 하나를 읽고 쓰는 도구(맵 정의 · 사용자 바인딩 공용)
        friend struct InputRemapSerializer; ///< 사용자 바인딩 읽기가 액션마다 현재 바인딩을 바꾼다(`applyUserBindings`)

    private:
        /** @brief 레이어 스택 한 칸입니다(`pushLayer`). */
        struct LayerStackEntry
        {
            hashed_string _name{};
            uint64        _id{ 0 };
            bool          _bBlockLower{ false };
        };

        /** @brief `update` 가 평가를 마친 뒤 콜백을 부를 액션 하나입니다. 콜백이 액션을 지우면 세대가 바뀌어 건너뛴다. */
        struct PendingDispatch
        {
            uint32 _index{ 0 };      ///< `_listActionEntry` 인덱스
            uint32 _generation{ 0 }; ///< 평가할 때의 `ActionEntry::_generation`
            bool   _bPreviousDown{ false };
        };

        /** @brief 스택 밖에서 켜 둔 요청 하나입니다(`enableLayer`). */
        struct LayerEnableRequest
        {
            hashed_string _name{};
            uint64        _id{ 0 };
        };

        /** @brief 파일 · `setLayerEnabled` · 스택 · `enableLayer` 가운데 하나라도 켰으면 true 입니다(스택의 가림은 보지 않는다). */
        bool isLayerRequested( const LayerDef& layer ) const;
        /** @brief 칸이나 켜기 요청 @p id 의 구독이 풀렸습니다. */
        void releaseLayer( uint64 id );

        /**
         * @brief 맵 파일이 정하는 칸 묶음입니다(언리얼 `UInputMappingContext` 자리). 다시 읽기는 이 묶음 하나를 갈아 끼운다.
         * @details 레이어 스택 · 켜기 요청은 레이어를 번호가 아니라 이름으로 들고 있어서, 갈아 끼운 뒤 다시 맞출 것이 없다.
         *          바인딩의 `_cachedLayerIndex` 는 같은 묶음의 `_listLayerEntry` 를 가리키므로 함께 옮겨진다.
         */
        struct MapDef
        {
            unordered_map<hashed_string, uint32>        _mapAction{};       /**< 액션 이름에서 `_listActionEntry` 인덱스를 찾는 맵입니다. */
            unordered_map<hashed_string, uint32>        _mapLayer{};        /**< 레이어 이름에서 `_listLayerEntry` 인덱스를 찾는 맵입니다. */
            PagedArray<ActionEntry, PagedArraySequence> _listActionEntry{}; /**< 액션 슬롯을 소유하는 저장소입니다. 방송 중인 콜백이 새 액션을 만들어도 그 액션의 델리게이트가 옮겨지지 않게 주소가 고정된 줄에 둔다(언리얼 `TChunkedArray`). */
            vector<LayerDef>                            _listLayerEntry{};  /**< 레이어를 소유하는 저장소입니다. 안정된 인덱스로만 접근하고, `ActionBinding::_cachedLayerIndex` 가 이 인덱스를 참조합니다. */
            vector<hashed_string>                       _listActionName{};
            vector<hashed_string>                       _listLayerName{};
            vector<SourceRecord>                        _listSource{};                                     /**< 읽은 파일(묶음 순서). */
            uint32                                      _currentSourceIndex{ 0 };                          /**< 새로 만드는 액션 · 레이어가 속할 파일입니다. 읽기가 끝나면 마지막 파일이라 패널이 새로 만든 것은 묶음의 차이 파일로 간다. */
            InputMapVirtualCursor                       _virtualCursorStick{ InputMapVirtualCursor::Off }; ///< 맵 전체가 켜는 가상 커서(`<InputMap virtualCursor>`. 레이어 값은 `LayerDef`)

            /**
             * @brief 정의 · 바인딩 · 파일 기록의 사본입니다. 콜백 구독과 액션의 프레임 상태(`ActionEntry::_state`)는 옮기지 않는다 — 구독은 건 쪽의 것이고 사본은 빈 칸으로 선다.
             * @details 바인딩의 눌림 상태(`BindingEntry::_state`)는 베낀 값이라 장치와 맞지 않는다. 사본을 맵에 끼우는 쪽이 `rebuildBindingStates` 로 다시 잡는다.
             */
            [[nodiscard]] MapDef cloneWithoutCallbacks() const;
        };

        /**
         * @brief `loadSources` 가 읽어 겹침 검사까지 마친 묶음 한 벌입니다(언리얼이 매핑 컨텍스트 에셋을 메모리에 두어 PIE 를 다시 시작해도 다시 읽지 않는 자리).
         * @details 읽은 직후의 정의라 재배치 · 콜백 · 프레임 상태가 없다. 맵을 비워도(`clear`) 남고, 같은 묶음을 다시 읽으라 할 때 `_digest` 가 그대로면 `_def` 를 베낀다.
         */
        struct LoadedSourceList
        {
            vector<AssetID> _listAsset{}; ///< 읽은 묶음(차례 포함)
            AssetReadDigest _digest{};    ///< 읽으며 기댄 파일(부모 · 덮어쓰기 층 포함)
            MapDef          _def{};
        };

    private:
        InputSubsystem*                    _pInput;
        MapDef                             _def;
        shared_ptr<const LoadedSourceList> _pLoadedSourceList;  ///< 마지막으로 성공한 `loadSources` 의 결과. 바꾸지 않는 값이라 맵을 복사해도 함께 쥔다
        vector<LayerStackEntry>            _listLayerStack;     /**< 막지 않는 칸(push 순서, 아래부터) 다음에 막는 칸입니다. */
        vector<LayerEnableRequest>         _listLayerEnable;    /**< 스택 밖에서 켜 둔 요청입니다(`enableLayer`). */
        uint32                             _bindingRevision;    ///< 바인딩이 바뀔 때마다 오르는 번호입니다(`getBindingRevision`).
        uint64                             _lastLayerRequestID; /**< 마지막으로 내준 칸 · 요청의 id 입니다(0 은 없음). */
        InputActionBuffer                  _actionBuffer;
        uint32                             _nextGeneration;
        InputAccessibilitySettings         _accessibility;
        const InputMap*                    _pAccessibilitySource; ///< 설정을 함께 읽는 맵(빌림, 없으면 nullptr — `shareAccessibilitySettings`)
        float32                            _totalElapsedTime;
        float32                            _lastDeltaSeconds; ///< 가장 최근 `update` 의 프레임 시간. 프레임 시간 곱 바인딩이 쓴다.
        optional<InputUserDevices>         _userDevices;      /**< 이 맵이 읽는 사용자 장치입니다. 없음이면 모든 장치입니다(`setUserDevices`). */
        uint8                              _bSuppressBaseActionOnChord : 1;
        uint8                              _bKeyboardFocusIgnored      : 1; /**< 키보드 포커스와 상관없이 키를 읽습니다(디버그 키 맵). */
        uint8                              _bReadsToolKeyboard         : 1; /**< 도구 포커스 동안에도 키를 읽습니다(에디터 맵). */
        uint8                              _bReadsToolShortcut         : 1; /**< 도구 포커스 동안에도 Ctrl · Alt 단축키는 읽습니다(셸 디버그 키 맵). */
        [[maybe_unused]] uint8             _reservedFlags              : 4;
        SubscriptionList<>                 _layerSubscriptions;  ///< 칸 · 켜기 요청의 구독입니다
        vector<PendingDispatch>            _listPendingDispatch; ///< `update` 만 쓰는 자리. 프레임마다 할당하지 않으려고 용량을 남겨 둔다
    };
} // namespace sw
