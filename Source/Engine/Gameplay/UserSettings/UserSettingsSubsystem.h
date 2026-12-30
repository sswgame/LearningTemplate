/**
 * @file UserSettingsSubsystem.h
 * @brief 사용자 설정(플레이어 옵션 메뉴)의 값, 보류, 적용, 되돌리기, 저장과 메뉴 UI 가 부르는 바인딩 API 를 정의합니다.
 *
 * 흐름: 메뉴가 `setPendingValue` 로 보류 값을 넣으면 `applyPending` 이 대상(전역 변수, 핸들러)에 넣고 사용자 파일에 저장합니다.
 * 화면 방식처럼 `confirm` 가 있는 설정은 `confirmChanges` 를 그 시간 안에 부르지 않으면 `update` 가 되돌립니다.
 * 설정은 세이브 게임과 별개인 사용자 파일(사용자 폴더의 `usersettings.json`)에 저장합니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"
#include "Core/Time/Countdown.h"

#include "Engine/Base/Subsystem/EngineSubsystemHost.h"
#include "Engine/Data/Content/AssetID.h"
#include "Engine/Gameplay/UserSettings/UserSettingsEngineHandlers.h"
#include "Engine/Gameplay/UserSettings/UserSettingsFileContent.h"
#include "Engine/Gameplay/UserSettings/UserSettingsHandlerRegistry.h"
#include "Engine/Gameplay/UserSettings/UserSettingsSchema.h"
#include "Engine/System/Config/EngineDefaultAssets.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    enum class InputGlyphStyle : uint8;

    struct HardwareDetectionResult;
    struct InputKey;

    class IEngineRenderer;

    /** @brief 키 바인딩이 겹칠 때의 처리입니다. */
    ENUM()
    enum class UserSettingBindingPolicy : uint8
    {
        Reject, ///< 겹치면 받지 않는다(메뉴가 "이미 X 에 쓰입니다" 를 묻는다)
        Swap,   ///< 겹친 설정에 이 설정의 지금 키를 줍니다.
    };

    /** @brief 변경 통보의 종류입니다. */
    ENUM()
    enum class UserSettingEventType : uint8
    {
        PendingChanged,  ///< 보류 값이 바뀜(`_settingID`)
        Applied,         ///< 대상에 들어감(`_settingID`)
        Reverted,        ///< 보류 값을 버림(`_settingID`)
        ConfirmStarted,  ///< 확인 대기 시작(카운트다운)
        Confirmed,       ///< 확인했습니다.
        ConfirmTimedOut, ///< 확인하지 않아 되돌렸습니다.
        Loaded,          ///< 사용자 파일을 읽었거나 기본값으로 되돌리는 등 전체가 바뀌었습니다.
    };

    /** @brief 변경 통보 하나입니다. 전체 이벤트(확인, 로드)는 `_settingID` 가 비어 있습니다. */
    struct UserSettingEvent
    {
        hashed_string        _settingID{};
        UserSettingEventType _type{ UserSettingEventType::PendingChanged };

        /**
         * @brief 이 통보로 설정 @p settingID 의 적용 값(`UserSettingsSubsystem::getAppliedValue`)이 바뀌었을 수 있으면 true 입니다.
         * @details 보류 값(메뉴에서 바꾸는 중)과 확인 대기 시작은 적용 값이 아니다 — 적용 · 되돌리기 · 확인 · 로드만 본다. 전체 이벤트(`_settingID` 가 빔)는 모든 설정에 해당한다.
         */
        bool hasAppliedValueChange( const hashed_string& settingID ) const
        {
            const bool bCompleted = _type != UserSettingEventType::PendingChanged && _type != UserSettingEventType::ConfirmStarted;
            return bCompleted && ( _settingID.empty() || _settingID == settingID );
        }
    };

    SW_DECLARE_DELEGATE( void, UserSettingEventListener, const UserSettingEvent& );
    SW_DECLARE_MULTI_CAST_DELEGATE( void, UserSettingEventDelegate, const UserSettingEvent& );

    class UserSettingsSubsystem;

    /**
     * @class UserSettingsSubsystem
     * @brief 엔진 서비스(`engine::getUserSettingsManager`, 게임에서도 보입니다)입니다. 스키마, 값, 사용자 파일, 핸들러 레지스트리를 가집니다.
     * @details 게임 스레드 전용이다. 대상 적용은 게임 스레드에서 일어나고, 창과 스왑체인 변경은 화면 요청으로 미뤄 호스트가 프레임 맨 앞에서
     *          처리한다(`applyDisplayRequest`). 상태는 셋으로 나눠 든다 — 값(`ValueTable`), 확인 대기(`ConfirmCountdown`), 사용자 파일(`UserFile`). 모듈이 등록한 통보와 핸들러는 모듈을 언로드하기 전에 제거한다(언로드 처리기).
     */
    REFLECT( DevReflect )
    class SW_API UserSettingsSubsystem : public Subsystem
    {
    public:
        /** @brief `applyPending` 의 결과입니다. */
        struct ApplyResult
        {
            uint32 _appliedCount{ 0 };         ///< 대상에 넣은 개수입니다.
            uint32 _failedCount{ 0 };          ///< 핸들러가 거절한 개수입니다.
            bool   _bNeedsRestart{ false };    ///< 다음 실행에 반영되는 값이 있는지 나타냅니다.
            bool   _bAwaitingConfirm{ false }; ///< 확인 대기(카운트다운)가 시작됐는지 나타냅니다.
            bool   _bSaved{ false };           ///< 사용자 파일에 썼는지 나타냅니다.
        };

        /**
         * @brief 형식이 정해진 설정 값을 읽는 핸들입니다. `UserSettingsSubsystem::resolveKey` 만 만들고, 그때 id 가 스키마에 있고 타입이 @p T 와 맞는지 확인합니다.
         * @details 글 id 로 바로 읽으면 모르는 id 와 타입이 틀린 설정이 조용히 false · 0 이 된다. 읽기 API 가 이 핸들만 받으므로 그 확인은 핸들을 푸는 한 곳에서 오류로 끝난다.
         *          핸들은 그것을 푼 관리자의 스키마가 살아 있는 동안만 쓴다(`shutdown` 이 스키마를 비우면 다시 푼다).
         */
        template <typename T>
        class SettingKey
        {
            static_assert( std::is_same_v<T, bool> || std::is_same_v<T, int32> || std::is_same_v<T, float32>, "UserSettingKey reads bool, int32 or float32" );

        private:
            friend class UserSettingsSubsystem;

            SettingKey( const hashed_string& settingID, uint32 settingIndex )
                : _settingID{ settingID }
                , _settingIndex{ settingIndex }
            {
            }

        private:
            hashed_string _settingID;
            uint32        _settingIndex;
        };

        /** @brief 키 바인딩 겹침 하나입니다. `_settingID` 가 비면 스키마 밖의 액션(`_action`)과 겹친 것입니다. */
        struct SettingBindingConflict
        {
            hashed_string _settingID{};
            hashed_string _action{};
        };

        /**
         * @class ValueTable
         * @brief 설정마다 기본 · 확정 · 보류 · 기동 값을 듭니다. 순번은 `UserSettingsSchema::getSettings` 와 같습니다.
         * @details 값끼리의 규칙을 여기서 지킨다: 확정과 같은 값을 보류하면 보류가 풀리고, 확정이 기본값 그대로면 기본값을 따라간다. 대상 적용 · 통보 · 저장은 서브시스템이 한다.
         *          공개인 것은 테스트가 리플렉션 칸(`_valueTable`)으로 읽기 때문이다.
         */
        class ValueTable
        {
        public:
            uint32        getCount() const { return static_cast<uint32>( _listRow.size() ); }
            const string& getDefault( uint32 settingIndex ) const { return _listRow[settingIndex]._defaultValue; }
            const string& getCommitted( uint32 settingIndex ) const { return _listRow[settingIndex]._committedValue; }
            const string& getStartup( uint32 settingIndex ) const { return _listRow[settingIndex]._startupValue; }
            /** @brief 메뉴가 보일 값입니다. 보류 값이 있으면 그것이고 없으면 확정 값입니다. */
            const string& getEffective( uint32 settingIndex ) const;
            bool          isPending( uint32 settingIndex ) const { return _listRow[settingIndex]._pendingValue.has_value(); }

            /** @brief 설정 하나를 더합니다. 확정 값도 기본값으로 시작합니다. */
            void append( const string& defaultValue );
            void clear() { _listRow.clear(); }
            /** @brief 기본값을 바꿉니다. 확정 값이 옛 기본값 그대로였으면(플레이어가 바꾸지 않았다) 함께 바꿉니다. */
            void setDefault( uint32 settingIndex, const string& value );
            /** @brief 확정 값을 바꿉니다. 보류 값은 그대로다. */
            void setCommitted( uint32 settingIndex, const string& value ) { _listRow[settingIndex]._committedValue = value; }
            /** @brief 지금 확정 값을 기동 값(이번 실행에 넣은 값)으로 적습니다. */
            void captureStartup( uint32 settingIndex );
            /** @brief 보류 값을 넣습니다. 확정 값과 같으면 보류가 아니다(메뉴의 "바뀐 것 있음" 표시가 꺼진다). */
            void setPending( uint32 settingIndex, const string& value );
            /** @brief 보류 값을 확정합니다(보류가 있을 때만 부른다). */
            void commitPending( uint32 settingIndex );
            /** @brief 보류 값을 버립니다. 버린 값이 확정 값과 달랐으면 true 입니다(미리 적용했으면 되돌려야 한다). */
            bool discardPending( uint32 settingIndex );
            /** @brief 보류를 모두 버리고 확정 값을 기본값으로 둡니다(사용자 파일을 읽기 직전). 기동 값은 그대로다. */
            void resetToDefaults();

        private:
            /** @brief 설정 하나의 값입니다. */
            struct Row
            {
                string           _defaultValue{};   ///< 기본값입니다(게임 프리셋 덮어쓰기 포함).
                string           _committedValue{}; ///< 확정 값입니다.
                string           _startupValue{};   ///< 기동 적용 때 넣은 값(`NeedsRestart` 판정)
                optional<string> _pendingValue{};   ///< 보류 값(없으면 보류가 아니다)
            };

            vector<Row> _listRow;
        };

        REFLECT_BODY( DevReflect );
        UserSettingsSubsystem();
        ~UserSettingsSubsystem() override;
        UserSettingsSubsystem( const UserSettingsSubsystem& )            = delete;
        UserSettingsSubsystem& operator=( const UserSettingsSubsystem& ) = delete;

        // ------------------------------------------------------------------------------
        // 1) 수명과 스키마
        // ------------------------------------------------------------------------------
        /**
         * @brief 키 바인딩 설정의 대상 맵을 더합니다(런타임 UI 의 행동 맵 등). 그 맵에 액션이 있는 키 바인딩 설정의 확정 값을 바로 넣습니다.
         * @details 키 바인딩 설정의 대상은 그 액션을 가진 맵이다 — 게임 맵(`UserSettingsTargets::_pInputMap`)을 먼저 보고, 없으면 더한 맵을 차례로 본다.
         *          겹침 검사의 문맥(레이어)도 그 맵에서 읽는다. 언리얼 Enhanced Input 의 사용자 설정이 등록된 모든 매핑 컨텍스트의 키를 바꾸는 것과 같다.
         *          돌려준 구독이 사라지면 뗀다 — 맵의 주인이 구독을 맵보다 먼저 놓는다. 이미 더한 맵이면 빈 구독이다.
         */
        [[nodiscard]] Subscription addKeyBindingInputMap( InputMap& inputMap );

        /** @brief 서브시스템 이름입니다(다른 선언의 의존 칸이 이 상수를 가리킨다). */
        SW_SUBSYSTEM_NAME( "UserSettings", MemoryTag::EngineMisc );
        static constexpr SubsystemHostMask kSubsystemHost = EngineSubsystemHost::kClient;
        /**
         * @brief 기동 순서의 자리 — 대상(전역 변수 · 명령줄 · 입력 맵 · 오디오 · 로컬라이제이션)을 묶고, 엔진 · 게임 스키마와 기동 전에 더한 스키마(`addStartupSchema`)를
         *        읽은 뒤 사용자 파일(없으면 하드웨어로 고른 프리셋)을 적용합니다. 화면 값은 창을 만드는 RHI 가 읽는다.
         * @details 스키마 · 사용자 파일이 틀려도 기동은 멈추지 않는다(오류로 알리고 옵션 메뉴가 비거나 기본값이다) — 화면을 못 띄우는 설정 파일 하나로
         *          게임이 안 뜨면 플레이어가 고칠 길이 없다.
         */
        SubsystemInitResult     initializeSubsystem() override;
        void                    shutdownSubsystem() override { shutdown(); }
        span<const utf8* const> getSubsystemDependencies() const override;
        /**
         * @brief `initializeSubsystem` 이 사용자 파일보다 먼저 읽을 스키마를 더합니다(개발 도구의 스키마 — 저장된 값이 버려지지 않게). 기동 전에 부릅니다.
         * @details 경로는 엔진 기본 에셋 표의 칸 @p pSchemaField 로 준다 — 표는 기동 단계에서 읽히므로 그때 그 칸의 값을 쓴다(코드에 경로를 적지 않는다).
         */
        void addStartupSchema( DataPath EngineDefaultAssets::* pSchemaField ) { _listStartupSchemaPath.push_back( pSchemaField ); }

        // ------------------------------------------------------------------------------
        // 2) 사용자 파일: 세이브 게임과 별개이며, 버전 번호와 버전 올리기 단계가 있는 플레이어 데이터
        // ------------------------------------------------------------------------------
        /** @brief `applyPending` 이 저장할 경로입니다. 비면 저장하지 않습니다(테스트와 헤드리스). 초기화 전에 정하면(기동 확장) 초기화가 그 자리를 읽고 쓴다. */
        void                setUserFilePath( const AbsolutePath& filePath ) { _userFile._path = filePath; }
        const AbsolutePath& getUserFilePath() const { return _userFile._path; }

        // ------------------------------------------------------------------------------
        // 3) 기동: 품질 자동 선택과 전체 적용
        // ------------------------------------------------------------------------------
        /**
         * @brief 모든 확정 값을 대상에 다시 넣습니다(기동 적용). 게임이 언어 팩과 입력 맵을 만든 뒤에도 부릅니다. 그 대상은 그때 생기기 때문입니다.
         * @details 첫 호출(엔진 기동)은 `NeedsRestart` 설정도 넣는다(이것이 "다음 실행" 의 적용이다). 그 뒤의 호출은 그 설정에 기동 때 값을 다시 넣는다.
         */
        void reapplyAll();

        // ------------------------------------------------------------------------------
        // 4) 메뉴 UI 바인딩: 나열, 값, 상태
        // ------------------------------------------------------------------------------
        const vector<UserSettingCategoryDef>& getCategories() const { return _schema.getCategories(); }
        /** @brief 카테고리의 설정을 표시 순서로 모읍니다. 이 플랫폼에서 쓸 수 없는 설정은 빠집니다. */
        void                  collectSettings( const hashed_string& categoryID, vector<const UserSettingDef*>& outListSetting ) const;
        const UserSettingDef* findSetting( const hashed_string& settingID ) const { return _schema.findSetting( settingID ); }
        /** @brief 메뉴가 보일 값입니다. 보류 값이 있으면 그것이고, 없으면 확정 값입니다. 없는 설정은 빈 문자열입니다. */
        string_view getValue( const hashed_string& settingID ) const;
        /** @brief 확정 값(적용 · 저장된 값)입니다. */
        string_view getAppliedValue( const hashed_string& settingID ) const;
        /**
         * @brief 형식이 정해진 읽기 핸들을 풉니다. id 가 스키마에 없거나 타입이 @p T 와 다르면 오류를 남기고 비어 있습니다(`UserSettings.KeyUnresolved`).
         * @details bool 은 `Bool`, int32 는 `Int`, float32 는 `Float` 설정만 받는다. 열거형 · 키 바인딩 · 글은 `getValue` 로 읽는다.
         */
        template <typename T>
        [[nodiscard]] optional<SettingKey<T>> resolveKey( const hashed_string& settingID ) const;
        /** @brief 메뉴가 보일 값(보류 값이 있으면 그것)입니다. 값은 정규화를 거쳐 들어오므로 해석은 실패하지 않습니다. */
        bool    getBoolValue( const SettingKey<bool>& key ) const;
        int32   getIntValue( const SettingKey<int32>& key ) const;
        float32 getFloatValue( const SettingKey<float32>& key ) const;
        /** @brief 열거형의 선택지입니다(공급자 설정은 지금 공급자가 주는 것). */
        void collectChoices( const hashed_string& settingID, vector<UserSettingOption>& outListChoice ) const;

        /** @brief 보류 값을 넣습니다. `Immediate` 설정은 바로 대상에 미리 적용합니다. 품질 번들의 프리셋과 Custom 도 함께 맞춥니다. */
        UserSettingSetResult setPendingValue( const hashed_string& settingID, string_view value );
        /**
         * @brief 설정 하나만 바로 확정해 대상에 넣고 파일에 씁니다. 다른 설정의 보류 값 · 확인 대기는 건드리지 않습니다(이 설정의 보류 값만 버립니다).
         * @details 게임 코드가 메뉴 밖에서 설정 하나를 바꿀 때 쓴다(카메라 시점 순환 · 디버그 HUD). `applyPending` 은 메뉴의 "적용" 이라 보류 중인 모든 값(확인을 기다리는 해상도까지)을 확정한다.
         *          품질 번들에 든 설정은 묶인 설정이 함께 바뀌어야 하므로 받지 않는다(오류 · `Rejected` — 메뉴 길 `setPendingValue` + `applyPending` 을 쓴다).
         */
        UserSettingSetResult applyValue( const hashed_string& settingID, string_view value );
        UserSettingSetResult setPendingBoolValue( const hashed_string& settingID, bool bValue );
        UserSettingSetResult setPendingIntValue( const hashed_string& settingID, int32 value );
        UserSettingSetResult setPendingFloatValue( const hashed_string& settingID, float32 value );

        bool isPending( const hashed_string& settingID ) const;
        bool hasPendingChanges() const;
        /** @brief 이 플랫폼에서 쓰고 의존 조건(`enabledWhen`)을 모두 만족하면 true 입니다(메뉴가 회색으로 보일지). */
        bool isSettingEnabled( const hashed_string& settingID ) const;

        // ------------------------------------------------------------------------------
        // 5) 적용, 되돌리기, 기본값, 확인 카운트다운
        // ------------------------------------------------------------------------------
        /** @brief 보류 값을 모두 확정하고 대상에 넣고 저장합니다. 바뀐 값에 `confirm` 가 있으면 확인 대기를 시작합니다. */
        ApplyResult applyPending();
        /** @brief 보류 값을 모두 버립니다. 미리 적용한 `Immediate` 값은 확정 값으로 되돌립니다. */
        void revertPending();
        /** @brief 카테고리의 설정을 기본값으로 보류합니다(`applyPending` 으로 확정). */
        void resetCategoryToDefaults( const hashed_string& categoryID );
        /** @brief 확인 대기 중인지 반환합니다. */
        bool isAwaitingConfirm() const { return _confirm.isActive(); }
        /** @brief 확인 대기의 남은 초입니다(메뉴의 "N 초 뒤 되돌립니다"). */
        float32 getConfirmSecondsLeft() const { return _confirm.getRemaining(); }
        /** @brief 확인 대기 중인 값을 받아들입니다. */
        void confirmChanges();
        /** @brief 확인 대기 중인 값을 시간이 끝나기를 기다리지 않고 지금 되돌립니다(메뉴 · 에디터의 "되돌리기"). 시간 만료와 같은 알림을 보낸다. */
        void revertChangesNow();
        /** @brief 확인 대기 카운트다운을 진행합니다. 0 이 되면 바뀐 값을 되돌려 적용하고 저장합니다. 호스트가 프레임마다 부릅니다. */
        void update( RealSeconds deltaTime );
        /** @brief 다음 실행에 닿을 값(`NeedsRestart`)이 확정돼 있으면 true 입니다. */
        bool isRestartRequired() const;

        /**
         * @brief 기준과 다른 확정 값(보류 · 확인 대기 포함)을 기준으로 되돌려 대상에 다시 넣습니다. 파일에는 쓰지 않습니다. 기준이 없으면 아무 일도 하지 않습니다.
         * @details 자동화 세션이 다음 단계 앞에서 전역 변수와 함께 부른다(`AutomationSessionSubsystem::startStage`). 게임을 다시 시작해도 남는 사용자 설정이라 게임 인스턴스 수명이 아니다. 전역 변수 대상은 기동 적용처럼 넣는다 — 명령줄로 준 변수(`<Launch>`)를 덮지 않는다.
         *          다음 실행에 닿는 설정(`NeedsRestart`)은 확정 값만 되돌린다.
         * @return 되돌린 설정 수입니다.
         */
        uint32 restoreScenarioBaseline();

        // ------------------------------------------------------------------------------
        // 6) 키 바인딩과 글리프
        // ------------------------------------------------------------------------------
        /** @brief @p slotText 를 이 설정에 줄 때 겹치는 것을 찾습니다. 같은 범위(`context` 와 입력 맵 레이어)의 다른 키 바인딩 설정을 먼저 보고, 그다음 스키마 밖 액션을 봅니다. */
        [[nodiscard]] bool tryGetBindingConflict( const hashed_string& settingID, string_view slotText, SettingBindingConflict& outConflict ) const;
        /** @brief 키를 보류합니다. 겹치면 @p policy 대로 거절하거나 맞바꿉니다(겹친 설정에 이 설정의 지금 키). */
        UserSettingSetResult setPendingBinding( const hashed_string& settingID, string_view slotText, UserSettingBindingPolicy policy );
        /** @brief 메뉴가 보일 키 표기(보류 값 기준, 빈 값이면 입력 맵의 기본 키)입니다. 모르면 `[ ? ]` 입니다. */
        string getBindingGlyph( const hashed_string& settingID, InputGlyphStyle style ) const;

        // ------------------------------------------------------------------------------
        // 7) 통보, 레지스트리, 화면 요청
        // ------------------------------------------------------------------------------
        /** @brief 변경 통보 리스너를 붙이고 그 구독을 돌려줍니다. 구독이 사라지면 뗍니다(게임 스레드). */
        [[nodiscard]] Subscription registerEventListener( const UserSettingEventListener& listener );
        /** @brief 화면 설정의 지금 요청입니다(기동 때 창과 스왑체인을 만드는 쪽이 읽습니다). */
        const DisplaySettingsRequest& getDisplayRequest() const { return _engineHandlers.getDisplayRequest(); }
        /**
         * @brief 실행 중에 바뀐 화면 요청(창 방식 · 해상도 · VSync)이 있으면 꺼내 적용합니다. 호스트가 프레임 맨 앞(OS 메시지 처리 직후 — OS 리사이즈와 같은 자리)에서 부릅니다.
         * @details 순서: 렌더 스레드를 기다린다(`IEngineRenderer::waitRenderThreadIdle`) → VSync(`RHI::setVSync`) → 창 방식 · 크기(`GenericWindow::setDisplayMode`). 창 크기 통보는
         *          `Engine::onMainWindowResize` 로 가서 그곳이 스왑체인을 바꾼다 — 스왑체인을 바꾸는 길은 OS 리사이즈와 하나다.
         *          언리얼 `UGameUserSettings::ApplySettings` 가 Engine 모듈에서 해상도 · VSync 를 적용하는 자리다.
         * @param pEngineRenderer 렌더 창구입니다. 없거나 장치가 서지 않았으면(헤드리스 · 렌더러 없는 구성) 요청을 버립니다.
         */
        void applyDisplayRequest( IEngineRenderer* pEngineRenderer, GenericWindow& window );

    private:
        /**
         * @class ConfirmCountdown
         * @brief 확인 대기 하나입니다. 남은 시간과, 확인하지 않으면 되돌릴 값을 함께 듭니다.
         * @details 둘을 한 곳에 두어 한쪽만 비는 일이 없다(되돌릴 값만 남으면 그 뒤의 저장이 옛 값을 계속 쓴다). 비우기는 `_confirm = {}` 다.
         */
        class ConfirmCountdown
        {
        public:
            /** @brief 확인 대기 중인 설정과 확인 전 값입니다. */
            struct HeldValue
            {
                uint32 _settingIndex{ 0 };
                string _value{};
            };

            bool    isActive() const { return _countdown.isActive(); }
            float32 getRemaining() const { return _countdown.getRemaining(); }
            /** @brief 설정 @p settingIndex 의 되돌릴 값을 듭니다. 이미 들고 있으면 처음 값을 지킨다 — 두 번 바꾸고 시간이 다 되면 처음 화면으로 돌아가야 한다. */
            void hold( uint32 settingIndex, const string& confirmedValue );
            void start( Duration duration ) { _countdown.start( duration ); }
            /** @brief 시간을 진행합니다. 이번에 다 됐으면 true 이고, 부르는 쪽이 `release` 로 되돌릴 값을 꺼냅니다. */
            [[nodiscard]] bool update( RealSeconds deltaTime ) { return _countdown.update( deltaTime ); }
            /** @brief 설정 @p settingIndex 의 되돌릴 값입니다. 확인 대기 중이 아니면 nullptr 입니다. */
            const string* findHeldValue( uint32 settingIndex ) const;
            /** @brief 확인 대기를 끝내고 되돌릴 값을 돌려줍니다. */
            [[nodiscard]] vector<HeldValue> release();

        private:
            RealCountdown     _countdown; ///< 메뉴가 게임을 멈춰도 흐르는 실제 시간입니다.
            vector<HeldValue> _listHeld;
        };

        /** @brief 사용자 파일의 자리와, 읽은 파일에서 이 빌드가 모르는 몫입니다. 파일의 읽기 · 치우기 · 쓰기를 맡고, 값의 검사와 기본값과의 비교는 서브시스템이 한다. */
        struct UserFile
        {
            AbsolutePath            _path{};    ///< 비면 읽지도 저장하지도 않습니다(테스트와 헤드리스).
            UserSettingsFileContent _carried{}; ///< 이 빌드가 모르는 키 · 주인입니다. 저장이 원문 그대로 다시 쓴다.

            /** @brief 파일의 글입니다. 파일이 없으면(첫 실행이며 오류가 아니다) 비었고, 읽지 못하면 치운 뒤(`moveAside`) 비었습니다. */
            [[nodiscard]] optional<string> readText() const;
            /**
             * @brief JSON 글을 풀어 스키마에 있는 줄만 @p outListEntry 에 채우고, 모르는 키 · 주인은 `_carried` 에 둡니다. `Read` 가 아니면 둘 다 바꾸지 않습니다.
             * @details 모르는 키는 다른 구성(Dev 의 debughud) · 다른 판 빌드의 것일 수 있어 버리지 않는다.
             */
            [[nodiscard]] UserSettingsFileReadResult parse( string_view jsonText, string_view sourceName, const UserSettingsSchema& schema, vector<UserSettingsFileEntry>& outListEntry );
            /**
             * @brief 쓰지 못할 파일을 치우고 알립니다. 새 판 파일(`NewerThanBuild`)은 `<경로>.newer`(경고), 깨진 파일은 `<경로>.corrupt`(오류)로 옮깁니다.
             * @details 사용자 파일은 엔진 필수 데이터와 달리 복구가 필요하다. 조용히 기본값으로 덮지 않아야 사용자가 무엇이 있었는지 볼 수 있고, 다음 저장이 새 파일을 만든다.
             *          새 판 파일을 읽은 값에 옛 판 번호를 붙여 다시 쓰면 새 빌드가 멱등이 아닌 올림(`Scale`)을 또 돌린다.
             */
            void moveAside( UserSettingsFileReadResult reason ) const;
            /** @brief @p listEntry 와 보관분을 파일에 씁니다. 글을 못 만들면(잘못된 UTF-8 값) 있던 파일을 덮지 않습니다. 실패는 경고로 남기고 false 입니다. */
            [[nodiscard]] bool write( const UserSettingsSchema& schema, const vector<UserSettingsFileEntry::WriteEntry>& listEntry ) const;
        };

        /** @brief 키 바인딩 대상 맵의 구독이 풀렸습니다. 맵을 뗍니다(주소로만 찾는다 — 역참조하지 않는다). */
        void releaseKeyBindingInputMap( const InputMap* pInputMap );
        FUNCTION( TestCallable )
        bool appendSchema( bool bLoaded );
        /**
         * @brief 설정의 지금 선택지를 모읍니다. 공급자가 있으면 공급자 것, 비었으면 고정 `<Option>` 이 대체합니다.
         * @details 공급자와 고정 선택지를 함께 적은 설정(해상도)은 기본값과 지금 값이 목록에 없으면 뒤에 붙인다. 모니터를 바꿔도 현재 선택이 목록에서 사라지지 않게 하기 위해서다.
         */
        void collectChoicesOf( const UserSettingDef& def, vector<UserSettingOption>& outListChoice ) const;
        /** @brief 설정의 순번입니다. 스키마에 없거나 상태가 아직 없으면 비어 있습니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        optional<uint32> findIndex( const hashed_string& settingID ) const;
        /**
         * @brief 프리셋 @p preset 의 값마다 묶인 설정의 순번과 정규화한 값으로 @p func( memberIndex, normalized ) 를 부릅니다. @p func 가 false 를 돌려주면 그 값은 맞지 않은 것이다.
         * @return 없는 설정 · 받지 않는 값이 없고 @p func 가 모두 true 면 true 입니다(없는 설정 · 받지 않는 값은 건너뛴다). 몸통은 이 서브시스템의 .cpp 에만 있다.
         */
        template <typename Func>
        bool visitPresetMembers( const ScalabilityPresetDef& preset, Func&& func ) const;
        /** @brief `resolveKey` 의 본문입니다. 없거나 타입이 다르면 오류를 남기고 비어 있습니다. */
        [[nodiscard]] optional<uint32> resolveKeyIndex( const hashed_string& settingID, UserSettingType expectedType ) const;
        /** @brief 핸들이 가리키는 지금 값입니다. 다른 스키마에서 푼 핸들이면 단언으로 멈춥니다. */
        const string&        getKeyValue( const hashed_string& settingID, uint32 settingIndex ) const;
        bool                 isEnabledAt( uint32 settingIndex ) const;
        bool                 isAvailableAt( uint32 settingIndex ) const;
        [[nodiscard]] bool   applyToTarget( uint32 settingIndex, const string& value, bool bStartup );
        UserSettingSetResult setPendingAt( uint32 settingIndex, const string& normalized, UserSettingSetResult normalizeResult );
        /** @brief @p value 를 설정 @p settingIndex 의 값으로 정규화하고 선택지 · 키 겹침을 봅니다. 결과는 `Accepted` · `Clamped` · `Rejected` · `Conflict` 중 하나입니다. */
        UserSettingSetResult normalizeForSetting( uint32 settingIndex, string_view value, string& outNormalized ) const;
        void                 refreshScalabilityGroup( const ScalabilityGroupDef& group, bool bCommitted );
        void                 applyScalabilityPreset( const ScalabilityGroupDef& group, const hashed_string& presetName, bool bCommitted );
        /**
         * @brief 프리셋 @p presetName 의 값을 묶인 설정의 기본값으로 둡니다. 확정 값이 기본값 그대로였으면 함께 바꿉니다. 프리셋이 아니면(custom) 그대로다.
         * @details 스키마의 기본 프리셋(`appendSchema`)과 게임 기본값(`setGameDefault`)이 이 한 길을 지난다. 갈라지면 "기본값으로 되돌리기" 가 번들을 Custom 으로 떨어뜨린다.
         */
        void applyPresetDefaults( const ScalabilityGroupDef& group, const hashed_string& presetName );
        /** @brief 파일에 없던(@p listInFile 이 0) 묶인 설정의 확정 값을 프리셋 @p presetName 의 값으로 둡니다(옛 파일 — `loadUserFromDetachedText`). 프리셋이 아니면(custom) 그대로다. */
        void               fillMissingFromPreset( const ScalabilityGroupDef& group, const hashed_string& presetName, const vector<uint8>& listInFile );
        [[nodiscard]] bool tryGetEffectiveSlot( uint32 settingIndex, InputKey& outSlot ) const;
        hashed_string      findBindingContext( uint32 settingIndex ) const;
        /** @brief 두 키 바인딩 설정이 한 번의 누름에 함께 발화할 수 있으면(같은 문맥이거나 함께 켜진 레이어) true 입니다. 재배치 겹침이 이것으로 본다. */
        [[nodiscard]] bool isSameBindingContext( uint32 settingIndexA, uint32 settingIndexB ) const;
        void               broadcast( const hashed_string& settingID, UserSettingEventType type );
        /** @brief 기본값과 다른 확정 값만 사용자 파일에 씁니다(경로가 비면 쓰지 않고 false). 확인 대기 중인 설정은 되돌릴 값(옛 값)을 씁니다 — 확인 전에 꺼지면 다음 실행은 확인된 화면으로 뜬다. */
        [[nodiscard]] bool saveIfPathSet() const;
        /** @brief 확인받지 못한 값을 확인 전 값으로 되돌려 적용 · 저장하고 시간 만료 알림을 보냅니다(`update` 의 만료 · `revertChangesNow`). */
        void revertUnconfirmedChanges();
        /** @brief 스키마 XML 을 덧붙이고 검사합니다. 실패하면 덧붙인 것을 버리고 false 입니다. 새 설정은 기본값으로 시작합니다. */
        [[nodiscard]] bool loadSchema( const AssetID& assetID );
        /**
         * @brief 사용자 파일을 읽어 확정 값으로 씁니다. 파일이 없으면 false 입니다(첫 실행이며 오류가 아닙니다).
         *        깨졌거나 이 빌드보다 새 판이면 치우고(`UserFile::moveAside`) 기본값으로 시작하며 false 입니다(언리얼 `GameUserSettings` 도 판이 다르면 기본값).
         */
        [[nodiscard]] bool loadUserFile();
        /** @brief 사양에 맞는 품질 프리셋 이름입니다(첫 품질 번들에서 규칙 순서대로 첫 일치를 고르고, 없으면 `autoDetectFallback`). 번들이 없으면 빈 이름입니다. */
        hashed_string detectScalabilityPreset( const HardwareDetectionResult& probe ) const;
        /** @brief 자동 선택한 프리셋을 확정 값으로 씁니다(적용과 저장은 하지 않으며, 이어지는 `reapplyAll` 이 넣습니다). */
        [[nodiscard]] bool         applyAutoDetectedPreset( const HardwareDetectionResult& probe );
        const UserSettingsTargets& getTargets() const { return _engineHandlers.getTargets(); }
        /** @brief 대상을 정하고 엔진 핸들러를 올립니다. 스키마는 비어 있습니다. */
        FUNCTION( TestCallable )
        void initialize( const UserSettingsTargets& targets );
        /** @brief 값, 스키마, 통보, 핸들러를 모두 비웁니다. */
        FUNCTION( TestCallable )
        void shutdown();
        /**
         * @brief 팩 설정의 기본값 덮어쓰기(`PackEngineSettings::_mapUserSettingDefault`)를 등록합니다. 아직 바꾸지 않은 값(기본값)도 따라 바뀝니다.
         * @return 모르는 설정이거나 받을 수 없는 값이면 오류를 알리고 false 입니다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        bool setGameDefault( const hashed_string& settingID, string_view value );
        /**
         * @brief 사용자 파일의 JSON 글을 확정 값으로 씁니다(`loadUserFile` 의 본문). `Read` 가 아니면 상태를 바꾸지 않습니다.
         * @details 이전 판 글은 스키마 주인별 `<Upgrade>` 단계로 올린다. 모르는 키 · 주인은 원문 그대로 보관해 다음 저장에 다시 쓰고, 범위 밖 값은 맞춰 넣고(경고),
         *          형식이 틀린 값은 기본값으로 둔다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        UserSettingsFileReadResult loadUserFromDetachedText( string_view jsonText, string_view sourceName );
        /**
         * @brief 자동화 단계 경계의 기준으로 지금 확정 값을 기억합니다. 무인 실행의 기동이 적용(`reapplyAll`)을 마친 뒤 한 번 부릅니다.
         * @details 시나리오 체인은 단계마다 새 프로세스처럼 시작해야 한다. 세션은 전역 변수만 되돌리므로(`AutomationSessionSubsystem::startStage`) 핸들러 대상(언어 · 키 바인딩 · 화질 묶음)과
         *          확정 값 자체는 이 기준이 되돌린다 — 예전에는 시나리오마다 끝에서 손으로 되돌렸고, 지면 다음 단계로 샜다.
         */
        FUNCTION( TestCallable )
        void captureScenarioBaseline();

    private:
        PROPERTY( NoSave )
        UserSettingsSchema _schema;
        PROPERTY( NoSave )
        UserSettingsHandlerRegistry _registry;
        UserSettingsEngineHandlers  _engineHandlers;
        PROPERTY( NoSave )
        ValueTable                              _valueTable;
        UserFile                                _userFile;
        ConfirmCountdown                        _confirm;
        UserSettingEventDelegate                _onEvent;
        uint8                                   _bStartupApplied : 1;   ///< 첫 `reapplyAll`(기동 적용)이 지났는지 나타냅니다. 그 뒤로 `NeedsRestart` 값은 바뀌지 않습니다.
        vector<DataPath EngineDefaultAssets::*> _listStartupSchemaPath; ///< `addStartupSchema` 가 더한 스키마 칸(기동이 사용자 파일보다 먼저 읽는다)
        vector<ScalabilityPresetValue>          _listScenarioBaseline;  ///< 자동화 단계 경계의 기준 확정 값(`captureScenarioBaseline`). 설정 id 로 찾아 기준 뒤에 스키마가 늘어도 어긋나지 않는다. 비면 기준이 없다

    private:
        /** @brief 키 바인딩 대상 맵 등록의 구독입니다. 풀리면 `releaseKeyBindingInputMap` 이 불린다. 맨 끝 멤버라 먼저 사라져 남은 구독을 무효화한다. */
        Subscription::Target<const InputMap> _subscriptionTarget{ SW_DELEGATE_METHOD( Subscription::Target<const InputMap>::ReleaseFunction, &UserSettingsSubsystem::releaseKeyBindingInputMap, this ) };

        SW_SUBSYSTEM_SLOT( UserSettingsSubsystem, Required, GameVisible );
    };

    template <typename T>
    optional<UserSettingsSubsystem::SettingKey<T>> UserSettingsSubsystem::resolveKey( const hashed_string& settingID ) const
    {
        constexpr UserSettingType kExpectedType = std::is_same_v<T, bool> ? UserSettingType::Bool : ( std::is_same_v<T, int32> ? UserSettingType::Int : UserSettingType::Float );
        const optional<uint32>    settingIndex  = resolveKeyIndex( settingID, kExpectedType );
        if ( settingIndex.has_value() == false )
            return nullopt;
        return SettingKey<T>( settingID, *settingIndex );
    }
} // namespace sw
