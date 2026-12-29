/**
 * @file UIBindingManager.h
 * @brief 화면 하나의 바인딩 집합입니다. 문서의 바인딩 식을 해석해 위젯 필드와 소스(뷰모델 필드)를 연결하고, 바뀐 것만 씁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/UI/Binding/UIBindingConverterRegistrySubsystem.h"
#include "Engine/UI/Binding/UIBindingValue.h"
#include "Engine/UI/Document/UIBindingDef.h"
#include "Engine/UI/Interface/UIViewModel.h"
#include "Engine/UI/WidgetTree/WidgetGeometry.h"

#include "Foundation/Reflection/ReflectionMacros.h"

// 문서 속성 값의 바인딩 식(`{bind:_health, mode=TwoWay}`)을 해석한 결과입니다.
namespace sw
{
    /** @brief 바인딩 값의 출처입니다. */
    ENUM()
    enum class UIBindingSource : uint8
    {
        ViewModel, ///< `{bind:필드}` 입니다. 화면 뷰모델의 필드이며, 바뀐 필드 알림으로만 갱신합니다(UE5 MVVM).
        Poll,      ///< `{poll:필드}` 입니다. 화면 뷰모델의 필드를 매 프레임 비교합니다(개발 편의용이며 비용 카운터는 UI.PollBindings).
        Setting,   ///< `{setting:설정 id}` 입니다. 사용자 설정(`UserSettingsSubsystem`)의 값, 범위, 선택지, 사용 가능 여부입니다.
    };

    /** @brief 값이 흐르는 방향입니다. 식의 `mode=` 값은 열거자 이름 그대로다. */
    ENUM()
    enum class UIBindingMode : uint8
    {
        OneWay, ///< 소스에서 위젯으로만 흐릅니다.
        TwoWay, ///< 소스에서 위젯으로 흐르고, 사용자가 위젯 값을 바꾸면 위젯에서 소스로도 흐릅니다(슬라이더, 체크, 콤보, 텍스트 입력).
    };

    /**
     * @struct UIBindingExpression
     * @brief 바인딩 식 하나를 해석한 결과입니다. 형식은 `{종류:경로[, 키=값]*}` 이고, 종류는 `bind`, `poll`, `setting`, 키는 `mode`(OneWay, TwoWay),
     *        `format`(현지화 키이며 그 메시지 패턴에 `{value}` 로 넣습니다), `converter`(변환기 이름이며 `UIBindingConverterRegistrySubsystem` 에서 찾습니다)입니다.
     * @details 설정 바인딩은 양방향이 기본이다(옵션 메뉴의 줄은 값을 바꾸는 것이 일이기 때문이다). 공백은 무시한다.
     */
    struct SW_API UIBindingExpression
    {
        string          _path{};      ///< 뷰모델 필드 경로(`_health`, `_stats._armor`) 또는 설정 id 입니다.
        hashed_string   _format{};    ///< 현지화 메시지 패턴의 키입니다(비면 없음).
        hashed_string   _converter{}; ///< 변환기 이름입니다(비면 없음).
        UIBindingSource _source{ UIBindingSource::ViewModel };
        UIBindingMode   _mode{ UIBindingMode::OneWay };

        /**
         * @brief 식 @p text 를 해석합니다.
         * @return 형식이 틀리면(중괄호, 모르는 종류, 빈 경로, 모르는 키, 모르는 mode) 그 이유(영어)입니다.
         */
        [[nodiscard]] static expected<void> parse( string_view text, UIBindingExpression& outExpression );
    };

    struct UserSettingEvent;

    class LocalizationSubsystem;
    class UIScreen;
    class UIViewModel;
    class UserSettingsSubsystem;
    class Widget;

    /** @struct UIBindingContext @brief 바인딩 단계가 필요로 하는 것입니다. 현지화(형식 바인딩), 변환기 레지스트리, 사용자 설정(설정 바인딩)이 있습니다. */
    struct UIBindingContext
    {
        const LocalizationSubsystem*               _pLocalization{ nullptr };      ///< 형식 바인딩의 메시지 패턴입니다(없으면 값 텍스트를 그대로 씁니다).
        const UIBindingConverterRegistrySubsystem* _pConverters{ nullptr };        ///< 변환기 레지스트리입니다(없으면 변환기를 쓴 바인딩은 오류입니다).
        UserSettingsSubsystem*                     _pSettings{ nullptr };          ///< 설정 바인딩의 소스입니다(없으면 설정 바인딩은 오류입니다).
        bool                                       _bTextRevisionChanged{ false }; ///< 이번 프레임에 텍스트 버전이 바뀌었는지 나타냅니다. 바뀌었으면 형식 바인딩을 다시 씁니다.
    };

    /**
     * @class UIBindingManager
     * @brief 화면(`UIScreen`) 하나의 바인딩입니다(UE5 MVVM 의 바인딩 목록, 유니티 런타임 바인딩에 해당).
     * @details 문서의 식(`UIBindingDef`)을 해석해 연결하고(`bind`), 바인딩 단계(`update`)마다 바뀐 소스에 묶인 위젯 필드만 리플렉션으로 쓴다.
     *
     *          소스: `{bind:필드}` 는 뷰모델이 그 필드를 알렸을 때만(필드 통지) 쓰고, `{poll:필드}` 는 매 프레임 값을 비교한다(개발 편의용이며 비용 카운터는 `UI.PollBindings`).
     *          위젯 필드에 쓰면 그 위젯의 `notifyPropertyWritten` 이 파생 상태를 맞추고 필드에 맞는 무효화를 한다(텍스트와 크기 필드는 레이아웃, 색 필드는 그리기만).
     *          타입 검사는 연결할 때 한다. 소스와 필드의 종류가 맞지 않고 변환기도 없으면 오류(로그와 `getErrors`)이며 그 바인딩은 연결하지 않는다(조용히 0 이 되지 않게 하기 위해서다).
     *          양방향: 사용자가 위젯 값을 바꾸면(`Widget::notifyValueEdited`) 소스에 되쓰고 그 필드를 알린다. 같은 바인딩이 그 알림으로 위젯에 다시 쓰지는 않는다.
     *          뷰모델은 게임이 소유한다. 뷰모델이 먼저 지워지면 그 바인딩들을 해제한다(`onViewModelDestroyed`).
     *          뷰모델의 글 칸(`string`)을 글 위젯의 `_text` 에 묶으면 그 위젯은 늘 현지화해 푼다. 플레이어가 친 글처럼 풀면 안 되는 값은 칸에 `LocalizedMessage::literal` 로 넣는다.
     *
     *          설정 바인딩(`{setting:id}`, 기본 양방향): 값은 `getValue`(보류 값 우선)로 읽는다. 필드가 `_value` 이고 위젯에 `_minValue`, `_maxValue`, `_step` 이
     *          있으면 설정 정의의 범위를 채우고, 필드가 `_selectedIndex` 이고 위젯에 `_listChoice` 가 있으면 선택지(`collectChoices` 의 텍스트 키)를 채운다.
     *          `isSettingEnabled` 는 위젯의 사용 가능 여부로 쓴다. 사용자 입력은 `setPendingValue` 계열로 넣고 다음 단계에서 다시 읽는다(보정된 값이나
     *          거절된 값은 위젯이 설정 값으로 돌아간다). 다른 곳의 변경(되돌리기, 기본값, 확인 카운트다운의 자동 되돌림)은 변경 통보로 받고, 리스너는
     *          이 집합(곧 화면)이 지워질 때 해제한다. 게임 스레드에서만 쓴다.
     */
    class SW_API UIBindingManager final : public IUIViewModelListener
    {
    public:
        explicit UIBindingManager( UIScreen& screen );
        ~UIBindingManager() override;
        UIBindingManager( const UIBindingManager& )            = delete;
        UIBindingManager& operator=( const UIBindingManager& ) = delete;

        /** @brief 뷰모델을 바꿉니다(nullptr 이면 해제). 다음 `update` 가 다시 연결하고 모든 필드를 처음부터 씁니다. */
        void         setViewModel( UIViewModel* pViewModel );
        UIViewModel* getViewModel() const { return _pViewModel; }
        /** @brief 다음 `update` 가 바인딩을 다시 연결하게 합니다(식이 추가됐거나 변환기 레지스트리가 바뀌었을 때). */
        void markRebind() { _bBound = SW_FALSE; }

        /**
         * @brief 바인딩 단계입니다. 연결되지 않았으면 연결하고 모든 필드를 쓰며, 연결되어 있으면 바뀐 소스의 필드만 씁니다.
         * @param listBinding 화면의 바인딩 식입니다(`UIScreen::getBindings`).
         */
        void update( const vector<UIBindingDef>& listBinding, const UIBindingContext& context );
        /** @brief 사용자 입력이 위젯 @p widget 의 필드 @p propertyName 을 바꿨을 때 부릅니다. 양방향 바인딩이면 소스에 되씁니다. */
        void onWidgetValueEdited( Widget& widget, const hashed_string& propertyName );
        /** @brief 뷰모델 @p viewModel 이 지워질 때 부릅니다. 바인딩을 해제하고, 다음 `setViewModel` 까지 쉽니다. */
        void onViewModelDestroyed( UIViewModel& viewModel ) override;
        /** @brief 사용자 설정이 바뀌었을 때(변경 통보) 부릅니다. 다음 `update` 가 설정 바인딩을 다시 읽습니다. */
        void onSettingEvent( const UserSettingEvent& event );

        /** @brief 연결된 바인딩 수입니다(오류로 빠진 것은 제외). */
        uint32 getBindingCount() const { return static_cast<uint32>( _listBinding.size() ); }
        /** @brief 마지막으로 연결할 때의 오류입니다(파일, 줄, 식, 이유이며 영어). */
        const vector<string>& getErrors() const { return _listError; }
        /** @brief 이번 `update` 가 비교한 폴링 바인딩 수입니다(프로파일 카운터 UI.PollBindings). */
        uint32 getPolledCount() const { return _polledCount; }

    private:
        /** @struct ActiveBinding @brief 연결된 바인딩 하나입니다. 해석해 둔 식, 위젯 필드 경로, 소스 경로를 가집니다. */
        struct ActiveBinding
        {
            UIBindingExpression _expression;
            UIPropertyPath      _target;          ///< 위젯 기준 필드입니다.
            UIPropertyPath      _source;          ///< 뷰모델 기준 필드입니다.
            UIPropertyPath      _rangeMin;        ///< 설정 바인딩에서 위젯의 `_minValue` 입니다(없으면 무효).
            UIPropertyPath      _rangeMax;        ///< 설정 바인딩에서 위젯의 `_maxValue` 입니다.
            UIPropertyPath      _rangeStep;       ///< 설정 바인딩에서 위젯의 `_step` 입니다.
            UIPropertyPath      _choices;         ///< 설정 바인딩에서 위젯의 `_listChoice`(텍스트 목록)입니다.
            UIBindingConverter  _converter;       ///< 변환기입니다(이름이 비면 없음).
            UIBindingValue      _lastPollValue;   ///< 폴링에서 지난 프레임에 본 값입니다.
            hashed_string       _sourceField;     ///< 뷰모델의 맨 위 필드 이름입니다(알림 단위). 설정 바인딩이면 설정 id 입니다.
            uint64              _skipSerial{ 0 }; ///< 양방향에서 이 바인딩이 되쓰며 낸 알림 번호입니다. 그 알림으로는 위젯에 다시 쓰지 않습니다.
            WidgetID            _widget;
            bool                _bPollKnown{ false }; ///< 폴링에서 `_lastPollValue` 가 유효한지 나타냅니다.
            bool                _bDirty{ false };     ///< 설정에서 되쓴 뒤 다시 읽어야 하는지 나타냅니다(보정되거나 거절된 경우).
        };

        /** @brief 식을 모두 해석해 연결합니다. 오류는 `_listError` 와 로그에 남깁니다. */
        void bind( const vector<UIBindingDef>& listBinding, const UIBindingContext& context );
        /** @brief 식 하나를 해석해 연결합니다. 연결할 수 없으면 그 이유입니다. 뷰모델이 없어 쉬는 식은 성공이며 연결하지 않습니다. */
        [[nodiscard]] expected<void> bindOne( const UIBindingDef& desc, const UIBindingContext& context );
        /** @brief 설정 바인딩의 소스 종류를 정하고 범위와 선택지 필드를 찾습니다. 설정이 없으면 그 이유입니다. */
        [[nodiscard]] expected<void> bindSetting( ActiveBinding& binding, const Widget& widget, const UIBindingContext& context, ReflectBuiltinType& outSourceType ) const;
        /** @brief 설정 바인딩의 값을 읽고 범위, 선택지, 사용 가능 여부를 위젯에 씁니다(범위가 값을 제한하므로 값 필드보다 먼저 씁니다). */
        UIBindingValue readSetting( const ActiveBinding& binding, Widget& widget, const UIBindingContext& context );
        /** @brief 사용자 입력을 설정의 보류 값으로 넣습니다. */
        void writeSetting( ActiveBinding& binding, const Widget& widget );
        /** @brief 사용자 설정 변경 통보를 등록합니다(다른 서비스면 기존 구독을 풉니다). */
        void registerSettingsListener( UserSettingsSubsystem* pSettings );
        /** @brief 바인딩 하나의 소스 값을 읽어(변환기와 형식 적용) 위젯 필드에 씁니다. 필드가 바뀌었으면 위젯에 알립니다(`notifyPropertyWritten`). */
        void apply( ActiveBinding& binding, const UIBindingContext& context );
        /** @brief 소스 값에 변환기와 형식을 적용합니다. 변환기가 실패하면 false 입니다. */
        [[nodiscard]] bool transform( const ActiveBinding& binding, const UIBindingContext& context, UIBindingValue& inoutValue ) const;
        /** @brief 뷰모델의 관찰자 등록을 해제합니다. */
        void releaseViewModel();

    private:
        vector<ActiveBinding>  _listBinding;
        vector<string>         _listError;
        UIScreen*              _pScreen;
        UIViewModel*           _pViewModel;
        Subscription           _viewModelSubscription; ///< 뷰모델의 관찰자 등록입니다. 뷰모델이 지워지면 알림(`onViewModelDestroyed`)이 풉니다
        UserSettingsSubsystem* _pSettings;             ///< 변경 통보를 등록한 설정 서비스입니다(설정 바인딩이 없으면 nullptr).
        Subscription           _settingsSubscription;  ///< 그 통보의 구독입니다.
        uint64                 _seenSerial;            ///< 마지막 `update` 가 본 뷰모델 알림 번호입니다.
        uint32                 _polledCount;
        uint8                  _bBound           : 1; ///< 식을 해석해 연결했는지 나타냅니다(뷰모델이나 식이 바뀌면 다시 연결합니다).
        uint8                  _bApplying        : 1; ///< 위젯 필드에 쓰는 중인지 나타냅니다. 그 사이의 사용자 입력 알림은 되쓰지 않습니다.
        uint8                  _bSettingsChanged : 1; ///< 설정 변경 통보를 받았는지 나타냅니다. 받았으면 설정 바인딩을 모두 다시 읽습니다.
    };
} // namespace sw
