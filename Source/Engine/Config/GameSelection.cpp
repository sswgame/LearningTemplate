#include "pch.h"

#include "Engine/Config/GameSelection.h"

#include "Core/Base/BuildConfig.h"
#include "Core/File/FileUtil.h"
#include "Core/File/PathText.h"
#include "Core/Log/Logger.h"
#include "Core/Module/DynamicLibrary.h"
#include "Core/String/StringUtil.h"

#include "sw/config/ConfigConstants.h"

namespace sw
{
    namespace
    {
        struct GameSelectionInternal
        {
            /**
             * @brief 고른 게임 이름 — 고정 배열이라 상수 초기화되고 정적 소멸 · 할당자 순서와 엮이지 않는다(`DynamicLibrary` 의 옮긴 모듈과 같다).
             * @details 코어 범위의 `CrashHandlerSubsystem` 이 기동 스레드에서 한 번 적고 그 뒤에 읽는다. 읽는 쪽(모듈 · 설정 경로를 찾는 정적 함수)이 서비스 범위가 서기 전에도 묻고
             *          테스트도 범위 없이 묻는다(고르기 전이면 기본 게임) — 그래서 범위에 맡기지 않고 이 변수 하나가 소유한다. 지연 생성하는 접근자를 두지 않는다.
             */
            static inline utf8 s_arrName[GameSelection::kNameCapacity]{};

            /** @brief 고르지 않았을 때의 게임입니다 — Dev 는 빌드의 활성 게임(`Bin/Modules/ActiveGame.txt`), Shipping 은 베이크한 게임입니다. 없으면 빈 문자열입니다. */
            static string readDefaultName()
            {
                if constexpr ( build::kStaticModules ) // 정적 구성은 링크한 게임 하나다
                    return string{ config::kShippingGameName };

                string             text;
                const AbsolutePath path = DynamicLibrary::getModuleFolder().join( config::kFileActiveGame );
                if ( FileUtil::readTextFile( path, text ).has_value() == false )
                    return {};
                return string{ StringUtil::trim( text ) };
            }
        };
    } // namespace

    bool GameSelection::select()
    {
        // 정적 구성(배포 · 웹 · Android 개발)은 베이크한 게임 하나다(모듈은 정적 링크).
        if constexpr ( build::kStaticModules )
        {
            storeName( config::kShippingGameName );
            return true;
        }

        const string name = GameSelectionInternal::readDefaultName();
        if ( name.empty() )
        {
            SW_LOG_ERROR_ID( "GameSelection.NoGameSelectedMissing", "No game selected - %# is missing next to the modules (the build writes it)", config::kFileActiveGame );
            return false;
        }
        if ( isValidName( name ) == false ) // 이름이 경로 조각이 된다 — `/` · `..` 로 다른 폴더를 가리키지 못하게 막는다
        {
            SW_LOG_ERROR_ID( "GameSelection.GameNameTooLong", "Game name '%#' is too long or has characters other than letters, digits, '_' and '-'", name.c_str() );
            return false;
        }
        storeName( name );
        SW_LOG_INFO_ID( "GameSelection.GameBuildActiveGame", "Game %#", name.c_str() );
        return true;
    }

    void GameSelection::storeName( string_view name )
    {
        StringUtil::strncpy( GameSelectionInternal::s_arrName, string{ name }.c_str(), kNameCapacity );
    }

    bool GameSelection::isValidName( string_view name )
    {
        if ( name.empty() || name.size() >= kNameCapacity )
            return false;
        for ( const utf8 character : name )
        {
            const bool bAllowed = ( 'a' <= character && character <= 'z' ) || ( 'A' <= character && character <= 'Z' ) || ( '0' <= character && character <= '9' ) ||
                                  character == '_' || character == '-';
            if ( bAllowed == false )
                return false;
        }
        return true;
    }

    string GameSelection::getName()
    {
        const utf8* pName = GameSelectionInternal::s_arrName;
        if ( pName[0] != '\0' )
            return string{ pName };
        // 빈 이름으로 이어 가면 `Config/Game/.json` 같은 엉뚱한 경로를 찾다 늦게 진다.
        string name = GameSelectionInternal::readDefaultName();
        if ( isValidName( name ) == false )
            reportFatalError( "No valid game is selected - '%#' read from %# is not a game name", name.c_str(), config::kFileActiveGame );
        return name;
    }

    string GameSelection::getConfigPath()
    {
        return makePresetPath( config::kDirRuntimeGamePreset );
    }

    string GameSelection::getServerConfigPath()
    {
        return makePresetPath( config::kDirRuntimeServerPreset );
    }

    string GameSelection::makePresetPath( string_view folder )
    {
        StringBuilder<constant::buffer::kMax128> fileName;
        fileName.appendFormat( "%#.json", getName() );
        return PathText::joinPath( folder, fileName.view() );
    }
} // namespace sw
