/**
 * @file ScopedEnvironmentVariable.h
 * @brief 설정으로 고른 제공자를 로컬 가짜 끝점까지 잇는 끝단 테스트의 공용 부품입니다. 환경 변수 비밀, 제공자 파일 쓰기, 시한까지 돌리기를 한 벌로 둡니다.
 * @details 스위트 파일이 아니다 — 저장소 · 캐시 · 영수증 · 푸시 끝단 테스트(키트 DLL)가 include 한다. 실제 계정 · 키는 쓰지 않고 키는 케이스마다 새로 만든다(`INetSecurityProvider`).
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/File/FileUtil.h"
#include "Core/Process/Process.h"

#include "Framework/TestCaseRegistration.h"
#include "Framework/TestWait.h"

namespace sw::test
{
    /** @brief 케이스 동안만 환경 변수 하나를 정합니다. 운영과 같은 길(`ServerSecret::read`)로 비밀을 넘기려는 것입니다. */
    class ScopedEnvironmentVariable final
    {
    public:
        ScopedEnvironmentVariable( string_view name, string_view value )
            : _name{ name }
        {
            SW_EXPECT_TRUE( Process::trySetEnvironment( name, value ) );
        }
        ~ScopedEnvironmentVariable() { SW_EXPECT_TRUE( Process::tryUnsetEnvironment( _name ) ); }

        ScopedEnvironmentVariable( const ScopedEnvironmentVariable& )            = delete;
        ScopedEnvironmentVariable& operator=( const ScopedEnvironmentVariable& ) = delete;

    private:
        string _name;
    };

    /** @brief 끝단 테스트가 실제 소켓을 기다리는 시한입니다. 넉넉히 두되 통과하는 케이스는 왕복만큼만 걸립니다. */
    inline constexpr Duration kEndpointTimeout = Duration::fromSeconds( 20 );

    /** @brief 실제 소켓을 쓰는 끝단 테스트의 기다리기와 설정 글 짓기입니다. */
    struct OnlineEndpointTestUtil
    {
        /**
         * @brief @p isDone 이 참이 될 때까지 @p poll 를 돌립니다. 실제 소켓의 답은 시간이 들어 라운드 수로 셀 수 없습니다.
         * @return 시한 안에 끝났으면 true 입니다.
         */
        template <typename TPoll, typename TDone>
        [[nodiscard]] static bool pollUntil( TPoll&& poll, TDone&& isDone )
        {
            return waitUntil( [&poll, &isDone]()
            {
                if ( isDone() )
                    return true;
                poll();
                return false;
            }, kEndpointTimeout );
        }

        /** @brief 케이스 폴더에 글 파일 하나를 쓰고 절대 경로를 돌려줍니다(제공자 파일 · 신뢰 PEM). */
        [[nodiscard]] static string writeScratchText( string_view name, string_view text )
        {
            AbsolutePath path = makeScratchPath( name );
            SW_EXPECT_TRUE( FileUtil::writeFile( path, text ).has_value() );
            return path.str();
        }

        /** @brief 글을 JSON 문자열 안에 넣을 수 있게 고칩니다(PEM 의 줄바꿈 · 경로의 역슬래시). */
        [[nodiscard]] static string escapeJSONText( string_view text )
        {
            string escaped;
            escaped.reserve( text.size() );
            for ( const utf8 character : text )
            {
                if ( character == '\n' )
                {
                    escaped += "\\n";
                    continue;
                }
                if ( character == '\\' || character == '"' )
                    escaped.push_back( '\\' );
                escaped.push_back( character );
            }
            return escaped;
        }
    };

} // namespace sw::test
