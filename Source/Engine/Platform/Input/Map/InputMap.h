/**
 * @file InputMap.h
 * @brief 입력 맵 정의(`InputMapDef`)를 매 프레임 평가하고 액션 콜백을 부르는 `InputMap` 을 선언합니다.
 * @details `ActionBinding` 하나로 단일 슬롯, 1D/2D 합성 축, 스틱, 조합 키를 모두 표현한다.
 *          액션은 `ActionPhase` 상태 머신(Started, Ongoing, Triggered, Completed, Canceled)으로 평가하고,
 *          모디파이어 파이프라인(데드존, 축 반전, 감도 배율, 바인딩마다 부호 뒤집기)을 거친다. 시간을 쓰는 트리거는 바인딩마다 시간을 둘 수 있다
 *          (언리얼 Enhanced Input 의 `UEnhancedPlayerInput` 자리).
 *          맵이 드는 단위: 정의(액션 · 바인딩 · 레이어 · 파일 읽기 · 쓰기)는 `InputMapDef`(`getDef` · `editDef`), 켜고 쌓은 레이어는 `InputMapLayerStack`(`getLayerStack`),
 *          선입력 · 격투 커맨드는 `InputMap::ActionBuffer`(`getActionBuffer`), 플레이어 설정 · 토글은 `InputMap::AccessibilitySettings`(`getAccessibilitySettings`)다.
 *          플레이어 리매핑 파일은 `InputRemapSerializer`, UI 글리프는 `InputGlyphResolver` 가 맡는다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/PagedArray.h"
#include "Core/Container/RingBuffer.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Math/Math.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/Duration.h"

#include "Engine/Data/Asset/Cache/SharedAssetCache.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Data/Content/AssetReadTrace.h"
#include "Engine/Data/Content/AssetTypeRegistry.h"
#include "Engine/Platform/Input/Core/GamepadButton.h"
#include "Engine/Platform/Input/Core/Key.h"
#include "Engine/Platform/Input/IInputDevice.h"
#include "Engine/Platform/Input/Map/ActionBinding.h"
#include "Engine/Platform/Input/Map/InputMapDef.h"
#include "Engine/Platform/Input/Map/InputTriggerEvaluator.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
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

    struct InputPressInstant;

    class GamepadDevice;
    class InputSubsystem;
    class Subscription;

    /**
     * @class InputMap
     * @brief 정의 하나와 그 실행 상태(액션마다의 프레임 상태 · 콜백, 쌓은 레이어)를 들고 매 프레임 평가하는 액션 맵입니다.
     */
    REFLECT( DevReflect )
    class SW_API InputMap
    {
    public:
        /**
         * @class AccessibilitySettings
         * @brief 플레이어마다의 입력 설정(감도 · 축 반전 · 데드존 · 대각선 정규화 · 토글 액션)입니다. 값 칸은 그대로 읽고 쓰고, 토글 액션 목록만 함수로 바꿉니다.
         * @details `InputMap` 이 들고, 맵을 다시 읽어도 남는다(언리얼 Enhanced Input 의 `UEnhancedInputUserSettings` 자리).
         */
        class SW_API AccessibilitySettings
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
            AccessibilitySettings();

            /**
             * @brief 액션 @p action 을 토글 액션(한 번 눌러 켜고 다시 눌러 끈다 — 조준 · 달리기)으로 두거나 뺍니다.
             * @details 액션이 아직 없어도 된다. 맵이 그 이름의 액션을 만들면 그때부터 토글로 평가한다(`InputMap::isActionToggled`).
             */
            void setToggleAction( const hashed_string& action, bool bToggle );
            bool isToggleAction( const hashed_string& action ) const;

        private:
            vector<hashed_string> _listToggleAction; ///< 토글 액션 이름. 몇 개뿐이라 선형으로 찾는다
        };

        /**
         * @class ActionBuffer
         * @brief 선입력 링 버퍼와 커맨드 이력 링 버퍼입니다. `InputMap` 이 한 개를 들고 프레임마다 진행합니다.
         * @details 매핑(바인딩 · 레이어 · 평가)과 갈라 둔 까닭은 상태와 수명이 다르기 때문이다. 매핑은 데이터에서 오고, 이 버퍼는 게임플레이가 프레임마다 쓰고 비운다.
         *          언리얼은 Enhanced Input 이 매핑을 맡고 콤보 · 선입력은 게임플레이 쪽(GAS 의 입력 버퍼 등)이 맡는 것과 같은 나눔이다.
         *          틱 단위로 결정적인 격투 커맨드(롤백 넷코드, 바라보는 쪽 뒤집기)는 GameFramework 의 `InputCommandBuffer` 가 맡는다. 이 버퍼는 실시간 액션 이력이다.
         */
        class SW_API ActionBuffer
        {
        public:
            ActionBuffer();

            void clear();
            /** @brief 시간을 진행하고, 만료된 선입력과 이력 보관 시간(`kHistoryDuration`)이 지난 커맨드를 지웁니다. */
            void update( float32 deltaSeconds );
            /** @brief 이번 프레임에 트리거된 액션을 이력에 남깁니다(`InputMap::update` 가 부른다). */
            void recordTriggered( const hashed_string& action );

            /** @brief "236P"(하, 우하, 우 + 펀치) 같은 넘패드 표기를 액션 이름 시퀀스로 바꿔 `wasCommandSequenceTriggered` 로 검사합니다. */
            bool wasCommandPatternTriggered( const hashed_string& pattern, Duration maxWindow ) const;

        private:
            /** @brief @p maxWindow 안에 커맨드 시퀀스(예: ["Down", "DownRight", "Right", "Attack"])가 이어서 입력됐는지 검사합니다. 시간 창은 기술마다 달라 부르는 쪽이 넘긴다. */
            bool wasCommandSequenceTriggered( const vector<hashed_string>& listSequence, Duration maxWindow ) const;

        private:
            static constexpr uint32   kMaxBufferedActions = 16;
            static constexpr uint32   kMaxCommandHistory  = 32;
            static constexpr Duration kHistoryDuration    = Duration::fromSeconds( 2 ); ///< 이보다 오래된 커맨드 이력은 판정에 쓰지 않는다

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

        /**
         * @class ScopedDefEdit
         * @brief 맵에 끼운 정의를 고치는 범위입니다(`editDef`). 사라질 때 맵이 바뀐 바인딩의 눌림 상태를 다시 잡고 바인딩 번호를 올립니다.
         * @details 정의를 고치는 함수마다 상태 맞추기를 따로 두면 하나만 빠져도 바인딩과 상태의 번호가 어긋나거나, 이미 눌린 키가 새 누름으로 읽힌다.
         */
        class ScopedDefEdit
        {
        public:
            explicit ScopedDefEdit( InputMap& map )
                : _map{ map }
            {
            }
            ~ScopedDefEdit() { _map.finishDefEdit(); }
            ScopedDefEdit( const ScopedDefEdit& )            = delete;
            ScopedDefEdit& operator=( const ScopedDefEdit& ) = delete;

            InputMapDef* operator->() const { return &_map._def; }

        private:
            InputMap& _map;
        };

        REFLECT_BODY( DevReflect );
        using ActionCallbackDelegate = Delegate<void()>;

        /** @brief 입력 맵 파일의 접미사입니다. 쿠킹하지 않고 팩에 그대로 담는다. */
        static constexpr AssetSuffix kArrAssetSuffix[] = {
            { ".input.xml", AssetSuffixRole::Plain },
        };
        /** @brief 입력 맵 에셋 종류입니다(등록은 `InputMap.cpp` 의 `SW_SHARED_ASSET_CACHE` 가 로더를 더한다). 입력 맵 창이 이 접미사 표로 문서를 가른다. */
        static constexpr AssetTypeDesc kAssetType{ "InputMap", kArrAssetSuffix, static_cast<uint32>( SW_COUNT_OF( kArrAssetSuffix ) ), 0, {}, {} };
        /** @brief `loadSources` 가 읽어 둔 묶음을 다시 썼는지(적중) 새로 읽었는지(실패) 세는 계측 칸의 이름입니다(`CacheStats`). */
        static constexpr const utf8* kSourceListCacheName = "InputMapSourceList";

        InputMap();

        // ------------------------------------------------------------------------------
        // 1) 정의와 수명 주기
        // ------------------------------------------------------------------------------
        /** @brief 지금 쓰는 정의입니다 — 액션 · 바인딩 · 레이어 조회와 파일 쓰기는 이것에 묻습니다. */
        const InputMapDef& getDef() const { return _def; }
        /** @brief 정의를 그 자리에서 고칩니다(`map.editDef()->bind( … )`). 액션의 콜백과 바뀌지 않은 바인딩의 상태는 남습니다. */
        [[nodiscard]] ScopedDefEdit editDef() { return ScopedDefEdit{ *this }; }
        /**
         * @brief 정의를 통째로 갈아 끼웁니다(다시 읽기 · 다른 맵의 정의를 베끼기). 앞 정의의 콜백과 액션 핸들은 무효가 됩니다.
         * @details 쌓은 레이어(`getLayerStack`)와 플레이어 설정은 남는다 — 넣은 쪽(폰 · 미니게임)이 살아 있고, 새 정의의 같은 이름 레이어에 다시 듣는다.
         */
        void setDef( InputMapDef def );
        /** @brief 액션, 레이어, 바인딩을 모두 비웁니다. */
        void clear();
        /** @brief 에셋 상대 경로에서 InputMap XML 을 로드합니다. 실패하면 맵은 콜백까지 부르기 전 그대로입니다. */
        [[nodiscard]] bool loadFromAsset( const AssetID& assetID );
        /**
         * @brief 이미 읽은 맵에 파일 하나에서 읽은 맵 @p added 의 레이어와 액션을 더합니다(컷씬 레이어 — 공유 캐시가 든 맵을 받아 파일을 읽지 않는다). 앞 액션의 콜백은 남습니다.
         * @details 묶음 파일의 글(`InputMapDef::writeSourceText`)로 더하므로 파일을 바로 더한 것과 검사 · 결과가 같다. 맵 전체 값은 `virtualCursor` 하나이고, 앞 파일이 이미 적었으면 오류다.
         *          이미 있는 액션 이름, 이미 있는 레이어를 `<layers>` 에 다시 정의한 것, 같은 레이어에서 같은 발화 규칙의 같은 입력(키 · 수정 키 · 단추)을
         *          다른 액션이 이미 쓰는 바인딩은 오류다. 실패하면 맵은 부르기 전 그대로다.
         * @return 모두 더했으면 true 입니다.
         */
        [[nodiscard]] bool appendMap( const InputMap& added );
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
         * @brief `InputMapDef::writeSourceText` 로 만든 파일마다의 글을 묶음 차례로 읽습니다. 디스크를 보지 않는다.
         * @details 에디터 InputMap 패널의 되돌리기 글이다(파일마다 몫을 그대로 돌려야 저장이 같은 파일로 간다). 겹침은 보지 않는다 — 패널은 겹친 바인딩을 알리고 고치게 두므로,
         *          거절하면 되돌리기가 문서를 잃는다. 실패하면 맵은 부르기 전 그대로다.
         */
        [[nodiscard]] bool loadSourceTexts( const vector<InputMapSourceText>& listSource );
        /**
         * @brief `InputMapDef::saveToString` 의 글(맵 파일 하나 — `loadFromAsset` 과 같은 형식)을 읽습니다. 읽은 파일은 @p sourceAssetPath 하나다(묶음이 아니다).
         * @details 파일 없이 글로 맵을 만드는 쪽(테스트)이 쓴다. 가상 커서 겹침도 `loadFromAsset` 처럼 거절하므로 편집 중인 맵의 되돌리기는 `loadSourceTexts` 다. 실패하면 맵은 부르기 전 그대로다(`loadFromAsset` 과 같다).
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
        // 2) 이벤트 기반 델리게이트 바인딩 — 돌려받은 구독이 사라지면 떨어진다(언리얼 Enhanced Input `BindAction` 의 핸들 자리를 소유 구독으로).
        //    액션 이름이 비었거나 델리게이트가 비었으면 빈 구독이다.
        // ------------------------------------------------------------------------------
        /** @brief 액션이 발화한(`Triggered`) 프레임마다 부를 델리게이트를 겁니다. 방아쇠 조건은 바인딩(`ActionTrigger`)이 정한다. */
        [[nodiscard]] Subscription bindActionCallback( const hashed_string& action, const ActionCallbackDelegate& callback );

        // ------------------------------------------------------------------------------
        // 3) LIFO 컨텍스트 스택, 모달/비모달 제어
        // ------------------------------------------------------------------------------
        /**
         * @brief 레이어를 스택에 넣어 켭니다. 돌려준 구독이 넣은 쪽의 것이며, 풀리면 그 칸만 빠집니다(언리얼 Enhanced Input 의 Add/RemoveMappingContext).
         * @details 같은 레이어를 여럿이 넣으면 칸도 여럿이다 — 한쪽이 빼도 남은 칸이 켜 둔다. 켬은 칸이 소유하므로(파일의 `enabled` 는 바꾸지 않는다) 빈 스택이 push 로 켠 레이어를 살려 두지 않는다.
         *          없는 레이어는 빈 레이어로 만든다. 맵을 다시 읽어도 칸은 남는다(넣은 쪽이 아직 살아 있다).
         * @param bBlockLower true 면 막는 칸이다. 막는 칸은 넣은 순서와 무관하게 막지 않는 칸 위에 선다 — 컷씬이 막는 동안 다시 빙의한 폰 · 미니게임이 레이어를 넣어도 막힌 채다
         *                    (언리얼의 이동 · 시선 무시가 매핑 문맥 스택과 따로인 것과 같다). 늘 켜지는 레이어(alwaysOn)는 막지 않는다.
         */
        [[nodiscard]] Subscription pushLayer( const hashed_string& layer, bool bBlockLower = false );
        const InputMapLayerStack&  getLayerStack() const { return _layerStack; }
        /** @brief 레이어를 스택 밖에서 켜 둘 때 씁니다(`InputMapLayerStack::enable`). 스택에 넣기는 없는 레이어를 만들어 주는 `pushLayer` 입니다. */
        InputMapLayerStack& getMutableLayerStack() { return _layerStack; }
        /** @brief 레이어 @p layer 가 지금 발화하면 true 입니다. 정의에 없는 레이어는 false 입니다. */
        bool isLayerEnabled( const hashed_string& layer ) const { return _layerStack.isLayerActive( layer, _def ); }

        // ------------------------------------------------------------------------------
        // 4) 감도, 축 반전, 데드존 모드, 접근성 설정
        // ------------------------------------------------------------------------------
        /** @brief 플레이어 설정(감도 · 축 반전 · 데드존 · 대각선 정규화 · 토글 액션)입니다. `clear` 나 맵 다시 읽기를 해도 남습니다. 다른 맵의 설정을 함께 쓰면 그 설정입니다. */
        const AccessibilitySettings& getAccessibilitySettings() const { return _pAccessibilitySource != nullptr ? _pAccessibilitySource->getAccessibilitySettings() : _accessibility; }
        /** @brief 이 맵의 플레이어 설정을 고칩니다(설정 화면). 다른 맵의 설정을 함께 쓰는 맵은 고칠 것이 없으므로 부르지 않습니다. */
        AccessibilitySettings& getMutableAccessibilitySettings()
        {
            SW_ASSERT( _pAccessibilitySource == nullptr );
            return _accessibility;
        }
        /** @brief @p source 의 플레이어 설정을 함께 읽습니다(로컬 멀티의 다른 사용자 · 포토 모드 — 실행 중 바뀐 감도 · 반전도 바로 듣는다). @p source 는 이 맵보다 오래 살아야 합니다. */
        void shareAccessibilitySettings( const InputMap& source ) { _pAccessibilitySource = &source; }

        void setBaseActionSuppressedOnChord( bool bSuppress ) { _bSuppressBaseActionOnChord = bSuppress ? SW_TRUE : SW_FALSE; }

        // ------------------------------------------------------------------------------
        // 5) 액션 선입력 버퍼링, 격투 커맨드 판정 — 트리거된 액션은 `update` 가 이력에 남긴다
        // ------------------------------------------------------------------------------
        const ActionBuffer& getActionBuffer() const { return _actionBuffer; }

        // ------------------------------------------------------------------------------
        // 6) 게임 안 키 리매핑 — 켜진 레이어까지 보는 재배치다. 정의만 보는 것은 `InputMapDef`, UI 글리프는 `InputGlyphResolver` 가 맡는다
        // ------------------------------------------------------------------------------
        /**
         * @brief 런타임에 액션의 키 바인딩을 바꿉니다. 바인딩 종류는 그대로이며, Chord 는 방아쇠만 바뀌고 수식 키는 남습니다.
         * @details 키 하나로 바꿀 수 없는 종류(합성 축, 스틱 등)면 바꾸지 않고 경고를 남긴 뒤 false 를 반환한다(`BindingTypes::findRebindSlotIndex`).
         *          단일 키로 바꿔 버리면 에디터에서 `Ctrl+S` 를 다시 잡을 때 수식 키가, A/D 축을 다시 잡을 때 축이 사라지기 때문이다.
         *          가상 커서가 마우스로 바꾸는 패드 버튼으로 바꾸려 해도 거절한다(맵 읽기와 같은 검사, `reportVirtualCursorConflict`).
         */
        [[nodiscard]] bool rebindSlot( const hashed_string& action, InputKey slot, uint32 bindIndex = 0 );
        [[nodiscard]] bool rebindWithResolution( const hashed_string& action, InputKey newSlot, ConflictResolution strategy = ConflictResolution::Swap, uint32 bindIndex = 0 );
        /** @brief @p layer 와 함께 발화할 수 있는 레이어(`canLayersFireTogether`)에서 다른 액션이 이미 그 슬롯을 점유하고 있는지 검사합니다. */
        bool hasBindingConflict( const InputKey& slot, const hashed_string& layer, string& outConflictingAction ) const;
        /**
         * @brief @p source 에 읽은 사용자 바인딩으로 액션마다 현재 바인딩을 통째로 바꿉니다. 기본 바인딩은 그대로라 `InputMapDef::resetActionToDefault` 가 되돌린다.
         * @details 이 맵에 없는 액션, 값 종류나 바인딩 수가 다른 액션, 이 맵에 없는 레이어나 가상 커서와 겹치는 바인딩을 가진 액션은 알리고 건너뛴다.
         *          에셋의 맵이 바뀌어 낡은 파일이 기동을 막지 않게 하고, 나머지 액션의 재배치는 남긴다.
         * @return 건너뛴 액션 수입니다.
         */
        uint32 applyUserBindings( const InputMapDef& source, string_view sourceName );

        // ------------------------------------------------------------------------------
        // 7) 입력 장치 연결
        // ------------------------------------------------------------------------------
        void setInputSubsystem( InputSubsystem* pInput ) { _pInput = pInput; }
        /**
         * @brief 이 맵이 입력 사용자 한 명의 장치만 읽게 합니다(로컬 멀티 — `InputUsers::open`). 없음이면 모든 장치를 읽습니다(혼자 하는 게임의 기본).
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
        /** @brief true 면 키보드 포커스가 도구(`InputKeyboardFocus::Tool`)인 동안에도 키를 읽습니다(에디터 입력 맵). */
        void setToolKeyboardReader( bool bReads ) { _bReadsToolKeyboard = bReads ? SW_TRUE : SW_FALSE; }
        /**
         * @brief true 면 키보드 포커스를 무시하는 맵(`setKeyboardFocusIgnored`)이 도구 포커스 동안에도 Ctrl · Alt 단축키 바인딩은 읽습니다(셸 디버그 키 맵의 리로드 단축키).
         * @details 도구 포커스가 가리는 것은 패널에 친 글자다. Ctrl · Alt 조합은 글자가 아니어서 에디터가 키보드를 쥔 편집 모드에서도 Ctrl+F8 이 발동해야 한다.
         *          맨 키(콘솔 여는 `~`)와 Shift 조합은 그대로 가린다. 언리얼 Slate 도 글 상자가 처리하지 않은 조합 키를 전역 명령 목록으로 올려 보낸다.
         *          에디터 맵에 같은 조합이 있으면 둘이 함께 발동하므로 셸 맵의 조합은 에디터 맵과 겹치지 않게 둔다.
         */
        void setToolShortcutReader( bool bReads ) { _bReadsToolShortcut = bReads ? SW_TRUE : SW_FALSE; }
        /** @brief 붙은 입력 서비스입니다. 판정 문턱은 맵이 아니라 그 서비스의 것이다(`InputSubsystem::getTriggerRules`). */
        InputSubsystem* getInputSubsystem() const { return _pInput; }

        // ------------------------------------------------------------------------------
        // 8) 액션의 프레임 상태(이름 조회와 O(1) ActionHandle 핫패스)
        // ------------------------------------------------------------------------------
        ActionHandle getActionHandle( const hashed_string& action ) const;
        /** @brief 바인딩이 바뀔 때마다(묶기 · 재배치 · 되돌리기 · 다시 읽기) 오르는 번호입니다. 글리프를 보이는 화면이 바뀌었는지 봅니다. */
        uint32 getBindingRevision() const { return _bindingRevision; }

        float32 getAxis1D( const hashed_string& action ) const;
        float2  getVector2D( const hashed_string& action ) const;

        bool wasActionTriggered( const hashed_string& action ) const;

        bool isActionDown( const hashed_string& action ) const;

        bool wasActionPressed( const hashed_string& action ) const;
        /**
         * @brief 이번 프레임에 액션이 눌린 순간입니다(서브틱 입력 — CS2 처럼 클릭한 순간의 시선으로 쏠 때 쓴다). 이번 프레임에 눌리지 않았으면 false 입니다.
         * @details 바인딩마다 그 바인딩이 완성된 순간(코드 · 조합이면 마지막으로 눌린 컨트롤)을 보고, 여러 바인딩이 함께 눌렸으면 가장 이른 것이다.
         *          아날로그 축의 임계처럼 누름 이벤트가 없는 바인딩만 눌렸으면 false 이다 — 그 순간을 모른다(지어내지 않는다).
         */
        [[nodiscard]] bool tryGetActionPressInstant( ActionHandle handle, InputPressInstant& outInstant ) const;

        bool wasActionReleased( const hashed_string& action ) const;

        float32 getActionHeldSeconds( const hashed_string& action ) const;

        ActionPhase getActionPhase( const hashed_string& action ) const;

    private:
        /** @brief 입력을 읽는 눈입니다. 게임이 보는 값과 장치 값은 개발 콘솔 · 포커스 · 캡처가 가린 키에서 달라진다. */
        ENUM()
        enum class SlotRead : uint8
        {
            Game,   ///< 게임이 보는 값. 콘솔이 쥔 키는 "안 눌림" 이다(`isSlotHiddenByConsole`).
            Device, ///< 가림과 상관없는 장치 값. 바인딩이 "보이게 되는 순간" 이미 눌려 있었는지 추적하는 데만 쓴다.
        };

        /** @brief 액션 하나의 프레임 상태입니다 — `update` 가 매 프레임 바꾼다(언리얼 `FInputActionInstance` 의 몫). 바인딩마다의 상태는 `BindingState` 다. */
        struct ActionFrameState
        {
            float2                 _currentValue;
            float32                _heldSeconds;
            ActionPhase            _currentPhase;
            uint8                  _bDown        : 1;
            uint8                  _bPressed     : 1;
            uint8                  _bReleased    : 1;
            uint8                  _bTriggered   : 1;
            uint8                  _bToggleState : 1; ///< 토글 액션의 켜짐. 토글 여부는 `AccessibilitySettings` 가 가진다(맵을 다시 읽어도 남게)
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

        /** @brief 바인딩 하나의 프레임 사이 상태와, 그 상태를 잡을 때의 바인딩 번호(`InputMapDef::BindingDef::_revision`)입니다. */
        struct BindingState
        {
            uint32            _revision{ 0 };
            InputBindingState _state{};
        };

        /** @brief 액션 하나의 실행 상태입니다. `InputMapDef::getActions` 와 같은 번호를 쓴다. */
        struct ActionState
        {
            vector<BindingState>      _listBinding; ///< `InputMapDef::ActionDef::_listBinding` 과 같은 번호(`syncActionStates` 가 맞춘다)
            ActionFrameState          _frame;
            ActionFrameState          _hiddenFrame; ///< `hideFrameEdges` 가 따로 둔 값(칸 안에 두어 액션이 늘고 줄어도 어긋나지 않는다)
            MulticastDelegate<void()> _onTriggered; ///< `bindActionCallback`
            uint32                    _generation;  ///< 액션 핸들의 세대. 지운 액션은 `kRemovedGeneration`

            ActionState()
                : _listBinding{}
                , _frame{}
                , _hiddenFrame{}
                , _onTriggered{}
                , _generation{ kRemovedGeneration }
            {
            }
        };

        /** @brief `update` 가 평가를 마친 뒤 콜백을 부를 액션 하나입니다. 콜백이 액션을 지우면 세대가 바뀌어 건너뛴다. */
        struct PendingDispatch
        {
            uint32 _index{ 0 };      ///< `_listActionState` 번호
            uint32 _generation{ 0 }; ///< 평가할 때의 `ActionState::_generation`
        };

        /**
         * @brief `loadSources` 가 읽어 겹침 검사까지 마친 묶음 한 벌입니다(언리얼이 매핑 컨텍스트 에셋을 메모리에 두어 PIE 를 다시 시작해도 다시 읽지 않는 자리).
         * @details 읽은 직후의 정의라 재배치가 없다. 맵을 비워도(`clear`) 남고, 같은 묶음을 다시 읽으라 할 때 `_digest` 가 그대로면 `_def` 를 베낀다.
         */
        struct LoadedSourceList
        {
            vector<AssetID> _listAsset{}; ///< 읽은 묶음(차례 포함)
            AssetReadDigest _digest{};    ///< 읽으며 기댄 파일(부모 · 덮어쓰기 층 포함)
            InputMapDef     _def{};
        };

        struct ActionFrameAccum;

        /** @brief 어떤 액션 핸들과도 맞지 않는 세대입니다(내주는 세대는 1 부터다). */
        static constexpr uint32 kRemovedGeneration = 0;

        /** @brief 새로 읽은 정의의 가상 커서 겹침을 보고 끼웁니다. 겹치면 알리고 false 이며 맵은 그대로입니다. */
        [[nodiscard]] bool applyLoadedDef( InputMapDef&& loaded, string_view sourceName );
        /** @brief `loadSources` 의 끝입니다 — 다 읽은 정의의 겹침을 보고 끼웁니다. 읽기(@p bRead)나 검사가 실패면 알리고 맵을 비웁니다(@p sourceName 은 마지막 파일). */
        [[nodiscard]] bool applySourceList( InputMapDef&& loaded, bool bRead, string_view sourceName );
        /** @brief 정의를 고치고 난 뒤의 정리입니다. 액션이나 바인딩이 바뀌었으면 상태를 맞추고 바인딩 번호를 올립니다. */
        void finishDefEdit();
        /**
         * @brief 액션 상태를 정의의 번호에 맞춥니다 — 새 액션 · 새 바인딩의 상태를 만들고, 바뀐 바인딩은 다시 잡고, 지운 액션의 핸들을 무효로 합니다.
         * @details 바인딩과 상태의 번호를 맞추는 자리는 여기 하나다. 바인딩은 자리가 아니라 번호(`BindingDef::_revision`)로 짝지어, 앞 바인딩을 지워도 남은 바인딩의 상태가 이어진다.
         */
        void syncActionStates();

        const ActionState* findActionState( const hashed_string& action ) const;
        const ActionState* getStateFromHandle( ActionHandle handle ) const;

        /** @brief 바인딩 하나의 눌림과 값을 장치에서 읽습니다. @p inoutState 는 프레임을 잇는 값(가상 조이스틱 앵커)만 바뀝니다. */
        bool evaluateBindingDown( const ActionBinding& binding, InputBindingState& inoutState, float2& outValue, SlotRead read ) const;
        /** @brief 단일 키 바인딩이 수정 키(Ctrl · Alt — 또는 같은 키의 Shift · Super 조합 바인딩이 지금 맞을 때)가 눌린 동안 물러나야 하는지 봅니다(`_bSuppressBaseActionOnChord`). */
        bool isBaseKeySuppressedByModifier( const ActionBinding& binding, SlotRead read ) const;
        /** @brief 게임패드 스틱 바인딩의 값을 데드존 · 응답 곡선 · 감도를 적용해 읽습니다. 연결이 없으면 false 입니다. */
        bool evaluateGamepadStick( const ActionBinding& binding, float2& outValue ) const;
        /** @brief 자이로 바인딩이 이번 프레임에 돈 각을 모드 · `hold` 버튼 · 감도를 적용해 읽습니다. */
        bool evaluateGamepadGyro( const ActionBinding& binding, float2& outValue ) const;
        /** @brief 패드 바인딩이 읽는 패드입니다(이 맵 사용자의 패드, 없으면 바인딩의 칸). 연결돼 있지 않으면 nullptr 입니다. */
        GamepadDevice* findBindingPad( const ActionBinding& binding ) const;
        /** @brief 가상 조이스틱 바인딩의 값을 읽습니다. 활성화 버튼을 처음 누른 지점이 앵커입니다. */
        bool evaluateVirtualJoystick( const ActionBinding& binding, InputBindingState& inoutState, float2& outValue, SlotRead read ) const;
        /** @brief 눌린 수정 키(Ctrl · Shift · Alt · Super)가 단축키 바인딩의 마스크와 정확히 같은지 봅니다. 방아쇠 키 자신이 수정 키면 그 키는 비교에서 뺍니다. */
        bool isShortcutModifierSetExact( const ActionBinding& binding, SlotRead read ) const;
        /** @brief 바인딩 하나의 프레임 상태(눌림 · 홀드 · 연타)를 갱신하고 액션 합산에 더합니다. */
        void updateBinding( const ActionBinding& binding, InputBindingState& state, float32 deltaSeconds, const int2& mousePosition, ActionFrameAccum& accum ) const;
        /** @brief 이번 프레임 합산으로 ActionPhase 를 전이합니다. */
        static void advanceActionPhase( ActionFrameState& frame, bool bPreviousDown, bool bAnyHoldReached );
        /**
         * @brief 새로 만드는 바인딩 상태입니다. 지금 장치가 눌려 있으면 `_bPhysicalDown` 을 미리 채워, 첫 `update` 에서 Pressed 가 아니라 Held 로 시작하게 합니다.
         * @details 바인딩 상태를 만드는 길은 `syncActionStates` 하나이고 이 함수를 거친다 — 빈 `InputBindingState{}` 를 직접 넣으면 이미 눌린 키가 한 번 새 누름으로 읽힌다.
         */
        InputBindingState makeBindingState( const ActionBinding& binding ) const;
        /** @brief 이 맵이 보는 키 하나의 눌림 상태입니다. `isKeyboardFocusIgnored` 면 장치 상태 그대로, 아니면 키보드 포커스를 따릅니다(`SlotRead::Device` 는 늘 장치 상태). */
        bool isKeyboardKeyDown( Key key, SlotRead read = SlotRead::Game ) const;
        /** @brief 포커스를 무시하는 맵이 지금 키보드를 보지 않아야 하면 true 입니다 — 도구 포커스 동안 도구 맵이 아닌 맵(`setToolKeyboardReader`). */
        bool isToolKeyboardHidden() const;
        /** @brief 슬롯을 읽을 장치입니다. 붙은 장치가 없거나, 이 맵 사용자의 것이 아니거나, @p read 가 게임 눈인데 콘솔 · 포커스가 가리면 nullptr 입니다. */
        const IInputDevice* findSlotDevice( const InputKey& slot, SlotRead read ) const;
        /** @brief 슬롯 하나의 눌림입니다. 키보드 슬롯은 `isKeyboardKeyDown` 과 같은 규칙을 따릅니다. */
        bool isSlotDown( const InputKey& slot, SlotRead read = SlotRead::Game ) const;
        /** @brief 이 맵의 사용자가 쓰는 슬롯입니다(`setUserDevices` — 패드는 짝지은 패드로 바꾼다). 사용자의 장치가 아니면 없음입니다. */
        optional<InputKey> findUserSlot( const InputKey& slot ) const;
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
        /** @brief 토글 액션(`AccessibilitySettings::setToggleAction`)이 지금 켜져 있는지입니다. 누를 때마다 뒤집히고, 토글에서 빠지면 꺼집니다. */
        bool        isActionToggled( const hashed_string& action ) const;
        bool        wasActionTriggered( ActionHandle handle ) const;
        bool        wasActionPressed( ActionHandle handle ) const;
        bool        wasActionReleased( ActionHandle handle ) const;
        float32     getActionHeldSeconds( ActionHandle handle ) const;
        float2      getVector2D( ActionHandle handle ) const;
        ActionPhase getActionPhase( ActionHandle handle ) const;
        FUNCTION( TestCallable )
        bool isActionHandleDown( ActionHandle handle ) const;

    private:
        InputSubsystem*                             _pInput;
        InputMapDef                                 _def;               ///< 고치는 길은 `editDef` · `setDef` 둘이다
        InputMapLayerStack                          _layerStack;        ///< 켜고 쌓은 레이어. 정의를 갈아 끼워도 남는다
        PagedArray<ActionState, PagedArraySequence> _listActionState;   ///< `InputMapDef::getActions` 와 같은 번호. 방송 중인 콜백이 새 액션을 만들어도 그 액션의 델리게이트가 옮겨지지 않게 주소가 고정된 줄에 둔다(언리얼 `TChunkedArray`)
        shared_ptr<const LoadedSourceList>          _pLoadedSourceList; ///< 마지막으로 성공한 `loadSources` 의 결과(바꾸지 않는 값)
        uint32                                      _syncedRevision;    ///< `_listActionState` 를 맞춘 정의의 번호(`InputMapDef::getRevision`)
        uint32                                      _bindingRevision;   ///< 바인딩이 바뀔 때마다 오르는 번호(`getBindingRevision`)
        uint32                                      _lastGeneration;    ///< 마지막으로 내준 액션 핸들의 세대
        ActionBuffer                                _actionBuffer;
        AccessibilitySettings                       _accessibility;
        const InputMap*                             _pAccessibilitySource; ///< 설정을 함께 읽는 맵(빌림, 없으면 nullptr — `shareAccessibilitySettings`)
        float32                                     _lastDeltaSeconds;     ///< 가장 최근 `update` 의 프레임 시간. 프레임 시간 곱 바인딩이 쓴다
        optional<InputUserDevices>                  _userDevices;          ///< 이 맵이 읽는 사용자 장치. 없음이면 모든 장치(`setUserDevices`)
        uint8                                       _bSuppressBaseActionOnChord : 1;
        uint8                                       _bKeyboardFocusIgnored      : 1; ///< 키보드 포커스와 상관없이 키를 읽는다(디버그 키 맵)
        uint8                                       _bReadsToolKeyboard         : 1; ///< 도구 포커스 동안에도 키를 읽는다(에디터 맵)
        uint8                                       _bReadsToolShortcut         : 1; ///< 도구 포커스 동안에도 Ctrl · Alt 단축키는 읽는다(셸 디버그 키 맵)
        [[maybe_unused]] uint8                      _reservedFlags              : 4;
        vector<PendingDispatch>                     _listPendingDispatch; ///< `update` 만 쓰는 자리. 프레임마다 할당하지 않으려고 용량을 남겨 둔다
    };

    /**
     * @brief 엔진이 플레이 중에 처음 쓰는 맵(포토 모드 · 컷씬)을 씬 미리 읽기가 붙들게 하는 캐시입니다("InputMap", 인스턴스화는 `InputMap.cpp`).
     * @details 나눠 받은 맵은 정의(`getDef`)의 원본이다 — 장치에 붙여 평가하는 맵은 쓰는 쪽이 따로 만든다. 게임 묶음은 `loadSources` 가 읽는다.
     */
    SW_DECLARE_SHARED_ASSET_CACHE( SW_API_EXTERN_TEMPLATE, InputMap );
} // namespace sw
