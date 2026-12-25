#include "pch.h"

#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/Logger.h"

#include "Game/Framework/Runtime/Base/GameData/GameSettings.h"
#include "Game/Framework/Runtime/Base/GameData/IGameSettingsOverride.h"

// 개발 구성에만 있다(GameFrameworkDev 모듈, 매니페스트가 배포에서 끈다). 배포에는 이 모듈이 없어 게임은 팩의 gamesettings 그대로 선다(끝점 · 서버 주소는 운영자가 gamesettings 에 적는 값이다).
namespace sw
{
    /** @brief `-gv_onlineServerAddress=<주소:포트>`: gamesettings 의 온라인 서버 대신 붙을 주소입니다(로컬 실행 `Scripts/network_sessions/online_service_session.py` · 자동화). */
    SW_TEST_GLOBAL_VARIABLE( sw::GlobalString, gv_onlineServerAddress, "", "gamesettings 의 온라인 서버 대신 붙을 주소 (주소:포트, 비면 gamesettings)" );
    /** @brief `-gv_gameServerAddress=<주소:포트>`: 시나리오가 붙을 게임 서버(허브 · 매치)의 주소입니다. 개발 명령 줄이 `{gv_gameServerAddress}` 로 읽습니다(띄우는 쪽이 빈 포트를 받아 준다 — `Scripts/network_sessions`). */
    SW_TEST_GLOBAL_VARIABLE( sw::GlobalString, gv_gameServerAddress, "", "시나리오가 붙을 게임 서버 주소 (주소:포트)" );
    /** @brief `-gv_telemetryUploadEndpoint=<주소>`: gamesettings 의 텔레메트리 끝점 대신 쓸 주소입니다(로컬 수신기 `Scripts/network_sessions/telemetry_session.py` · 자동화). */
    SW_TEST_GLOBAL_VARIABLE( sw::GlobalString, gv_telemetryUploadEndpoint, "", "gamesettings 의 텔레메트리 업로드 끝점 대신 쓸 주소 (비면 gamesettings)" );
    /** @brief `-gv_crashUploadEndpoint=<주소>`: gamesettings 의 크래시 보고 끝점 대신 쓸 주소입니다(로컬 수신기 · 자동화). */
    SW_TEST_GLOBAL_VARIABLE( sw::GlobalString, gv_crashUploadEndpoint, "", "gamesettings 의 크래시 보고 업로드 끝점 대신 쓸 주소 (비면 gamesettings)" );

    namespace
    {
        /** @brief 실행 인자의 끝점 · 서버 주소를 gamesettings 칸에 넣습니다. 상태가 없다 — 값은 위의 변수다. */
        class GameSettingsLaunchOverride final : public IGameSettingsOverride
        {
        public:
            void apply( GameSettings& settings ) override
            {
                replace( settings._onlineServerAddress, gv_onlineServerAddress.get(), "onlineServerAddress" );
                replace( settings._telemetryUploadEndpoint, gv_telemetryUploadEndpoint.get(), "telemetryUploadEndpoint" );
                replace( settings._crashUploadEndpoint, gv_crashUploadEndpoint.get(), "crashUploadEndpoint" );
            }

        private:
            /** @brief @p value 가 비어 있지 않으면 칸 @p field 를 그 값으로 바꾸고 알립니다(비면 gamesettings 그대로). */
            static void replace( string& field, const string& value, const utf8* pFieldName )
            {
                if ( value.empty() )
                    return;
                SW_LOG_INFO_ID( "GameSettingsLaunchOverride.FieldReplaced", "gamesettings %# '%#' is replaced by the launch argument '%#'", pFieldName, field.c_str(), value.c_str() );
                field = value;
            }
        };

        GameSettingsLaunchOverride                s_gameSettingsLaunchOverride;
        const IGameSettingsOverride::AutoRegister s_gameSettingsLaunchOverrideAutoRegister{ &s_gameSettingsLaunchOverride };
    } // namespace
} // namespace sw
