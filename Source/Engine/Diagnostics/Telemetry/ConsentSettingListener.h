/**
 * @file ConsentSettingListener.h
 * @brief 사용자 설정 하나를 동의 값으로 잇는 값 형식입니다. 텔레메트리(`telemetry.enabled`)와 크래시 보고(`telemetry.crashReports`)가 씁니다.
 * @details 언리얼 `CrashReportClient` 와 분석 공급자(`IAnalyticsProvider`)가 같은 동의 설정을 읽는 자리입니다. 읽지 못한 값 · 없는 설정은
 *          생성자가 받은 가장 좁은 동의로 알리므로, 설정 글이 틀려도 동의 없이 모으거나 올리는 길이 열리지 않습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Delegate/Delegate.h"

namespace sw
{
    struct UserSettingEvent;

    class UserSettingsSubsystem;

    /**
     * @class AppliedSettingListener
     * @brief 사용자 설정 하나의 적용 값을 구독합니다. `ConsentSettingListener` 의 형식 없는 바닥이고, 설정 헤더를 끌어오지 않으려고 몸통을 .cpp 에 둡니다.
     * @details 보류 값(메뉴에서 바꾸는 중)은 알리지 않습니다. 적용 · 되돌리기 · 확인 · 로드 뒤의 확정 값만 알립니다.
     */
    class SW_API AppliedSettingListener
    {
    public:
        AppliedSettingListener( const AppliedSettingListener& )            = delete;
        AppliedSettingListener& operator=( const AppliedSettingListener& ) = delete;

        /** @brief @p settings 에 잇고 지금 적용 값을 한 번 알립니다. 앞 구독은 대입이 풉니다. */
        void link( UserSettingsSubsystem& settings );
        /** @brief 구독을 풉니다. 이 뒤로는 알리지 않습니다. */
        void unlink();

    protected:
        explicit AppliedSettingListener( const utf8* pSettingID );
        ~AppliedSettingListener() = default; ///< 바탕 포인터로는 지우지 못한다(protected) — 가상일 까닭이 없다

        virtual void onAppliedValue( string_view text ) = 0;

    private:
        void onSettingEvent( const UserSettingEvent& event );
        void refresh();

    private:
        Subscription           _subscription; ///< 설정 변경 통보 구독(`link` ~ `unlink`)
        UserSettingsSubsystem* _pSettings;
        const utf8*            _pSettingID;
    };

    /**
     * @class ConsentSettingListener
     * @brief 설정 @p settingID 의 적용 값을 @p TConsent 로 읽어 듣는 쪽에 알립니다. 읽지 못하면 @p defaultConsent(가장 좁은 동의 — 보내지 않는 값)입니다.
     * @details 같은 값이어도 통보마다 알립니다. 듣는 쪽이 직접 바꾼 동의(`setConsent`)와 어긋나지 않게 지난 값을 들지 않습니다.
     * @tparam TConsent 동의 값 형식(`bool` · `CrashReportConsent`)
     */
    template <typename TConsent>
    class ConsentSettingListener final : public AppliedSettingListener
    {
    public:
        using Parser   = bool ( * )( string_view text, TConsent& outConsent );
        using Listener = Delegate<void( TConsent consent )>;

        ConsentSettingListener( const utf8* pSettingID, Parser parser, TConsent defaultConsent, Listener listener )
            : AppliedSettingListener{ pSettingID }
            , _parser{ parser }
            , _listener{ std::move( listener ) }
            , _defaultConsent{ defaultConsent }
        {
        }

    protected:
        void onAppliedValue( string_view text ) override
        {
            TConsent consent = _defaultConsent;
            if ( _parser( text, consent ) == false )
                consent = _defaultConsent; // 읽지 못한 값은 동의가 아니다
            _listener( consent );
        }

    private:
        Parser   _parser;
        Listener _listener;
        TConsent _defaultConsent;
    };
} // namespace sw
