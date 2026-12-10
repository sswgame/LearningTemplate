/**
 * @file DevCommandRegistrySubsystem.h
 * @brief 개발 명령(치트, 디버그 명령) 레지스트리와 `SW_DEV_COMMAND` 를 정의합니다.
 * @details 선언과 인자 도우미(`readDiskPathArgument` …)는 모든 구성에 있다 — 기능 파일의 명령 본문이 모든 구성에서 컴파일되게. 배포 구성은 `SW_DEV_COMMAND` 가
 *          등록하지 않아 레지스트리가 비어 있고, 본문은 부르는 곳이 없어 실행 파일에서 빠진다(`docs/agents/CppStyle.md "Build configuration switches"`).
 *          엔진 기능의 명령은 공개 API 만 쓰면 `Dev/Tools/Commands`(화면이 있어야 하는 것은 `Dev/Tools/Client`)에 둔다. 파일 안 상태나 파일 안 함수(HUD 섹션 · 감시 값과 같이 쓰는 것)를
 *          쓰는 명령만 그 기능의 `.cpp` 에 남는다 — 명령 하나 때문에 공개 API 를 늘리지 않는다.
 */
#pragma once
#include "Core/Base/DevSourcePath.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/String/StringUtil.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Base/Module/ModuleEntryRegistrar.h"
#include "Engine/Base/SceneIterationKey.h"

namespace sw
{
    /**
     * @brief 개발 명령이 일을 못 한 까닭입니다. 까닭이 비었으면 인자가 잘못됐다는 뜻이라 콘솔 · `<DevCommand>` 단계가 사용법(`_pUsage`)을 함께 알린다.
     * @details 본문이 bool 과 답 글을 따로 돌려주면 일을 못 하고도 까닭을 답에 적고 true 를 돌릴 수 있었다(시나리오는 답 글로 성공을 짐작했다). 실패는 이 형식으로만 낸다.
     */
    struct DevCommandFailure
    {
        string _reason; ///< 사람이 읽는 까닭(비면 인자가 잘못됐다)

        /** @brief 인자가 잘못됐다. 사용법을 알린다. */
        static unexpected<DevCommandFailure> invalidArguments() { return unexpected<DevCommandFailure>( DevCommandFailure{} ); }
        /** @brief 일을 못 했다. @p reason 이 비면 `invalidArguments` 와 같다(인자 도우미가 까닭을 적지 않은 경우). */
        static unexpected<DevCommandFailure> make( string_view reason ) { return unexpected<DevCommandFailure>( DevCommandFailure{ string( reason ) } ); }
    };

    /**
     * @brief 개발 명령이 일을 해냈을 때의 답입니다. 콘솔 · 로그에 남길 글을 담는다. 성공은 `ok` 로만 만든다.
     * @details 성공 값이 맨 `string` 이면 실패 문구를 돌려줘도 성공으로 읽혔다(`camera.preset` 이 디렉터를 못 찾고도 답 글을 돌려 시나리오가 통과했다).
     *          언리얼 `FConsoleCommandWithWorldArgsAndOutputDevice` 는 본문이 `void` 이고 답을 `FOutputDevice` 에 쓰기만 해 성공 여부가 형식에 없다.
     *          Godot `EditorCommandPalette` 의 `Callable` 도 결과를 돌려주지 않는다. 여기는 시나리오 `<DevCommand>` 단계가 결과로 판정하므로 성공을 이름 붙은 생성 함수로 가른다.
     */
    class DevCommandReply
    {
    public:
        /** @brief 일을 해냈다. @p text 는 콘솔 · 로그에 남길 답이다(비어도 된다). */
        [[nodiscard]] static DevCommandReply ok( string text )
        {
            DevCommandReply reply;
            reply._text = std::move( text );
            return reply;
        }

        /** @brief 답 글입니다. 로그 `%#` 도 이것을 읽는다(`FormatString::has_display_text`). */
        [[nodiscard]] string_view toString() const { return _text; }

    private:
        DevCommandReply() = default;

    private:
        string _text;
    };

    /** @brief 개발 명령 본문의 결과입니다. 성공은 `DevCommandReply::ok`, 실패는 `DevCommandFailure` 입니다. */
    using DevCommandResult = expected<DevCommandReply, DevCommandFailure>;

    /** @brief 개발 명령 하나의 본문입니다. @p listArgument 는 명령 이름 뒤의 단어입니다(따옴표로 묶은 것은 한 단어입니다). */
    using DevCommandFunc = DevCommandResult ( * )( const vector<string>& listArgument );
    /** @brief 씬 전체를 도는 개발 명령의 본문입니다(`SW_DEV_SCENE_COMMAND`). 레지스트리가 순회 열쇠를 넘긴다(틱 코드는 열쇠가 없다, `SceneIterationKey`). */
    using DevSceneCommandFunc = DevCommandResult ( * )( const SceneIterationKey& key, const vector<string>& listArgument );

    struct DevCommandRegistration;
    /** @brief 등록 줄 자신을 받는 명령 본문입니다. 실행 중에 지은 줄(반사 명령 `FUNCTION( DevCommand )`)이 쓴다 — 어느 함수를 부르는지는 줄의 `_pContext` 가 든다. */
    using DevBoundCommandFunc = DevCommandResult ( * )( const DevCommandRegistration& command, const vector<string>& listArgument );

    /** @brief 개발 명령 하나의 등록 줄입니다. 문자열은 등록한 이미지(모듈)의 정적 저장소에 있습니다. 세 본문 중 하나만 있고, 부르는 길은 `DevCommandRegistrySubsystem::run` 하나다. */
    struct DevCommandRegistration
    {
        const utf8*         _pName{ nullptr };      ///< 콘솔에 치는 이름입니다(점으로 묶습니다. 예: `debugdraw.category`). 대소문자를 가리지 않습니다.
        const utf8*         _pUsage{ nullptr };     ///< 사용법 한 줄(`teleport <object> <x> <y> <z>`)
        const utf8*         _pHelp{ nullptr };      ///< 설명 한 줄입니다.
        DevCommandFunc      _pFunc{ nullptr };      ///< 보통 명령
        DevSceneCommandFunc _pSceneFunc{ nullptr }; ///< 씬 전체를 도는 명령(`SW_DEV_SCENE_COMMAND`)
        DevBoundCommandFunc _pBoundFunc{ nullptr }; ///< 줄 자신을 받는 명령(실행 중에 지은 줄)
        const void*         _pContext{ nullptr };   ///< `_pBoundFunc` 가 읽는 문맥(지은 쪽이 소유한다)
        /**
         * @brief 로그 · 입력 기록에서 가릴 인자 자리입니다. 비트 i 가 i 번째 인자(명령 이름 뒤 1 부터)다(`SW_DEV_SECRET_COMMAND`).
         * @details 사용법의 자리 이름으로 짐작하면 `<token>` · `<ticket>` 처럼 적은 비밀이 그대로 남는다. 등록한 쪽이 자리를 밝힌다.
         */
        uint32 _secretArgumentMask{ 0 };
    };

    /**
     * @brief 개발 명령의 선택 불리언 인자(`hud on`, `cheat.god off` 등)를 읽습니다. 철자 표는 `StringUtil::tryParseBool` 하나입니다.
     * @details 명령마다 `== "on"` 을 손으로 비교하면 철자(`1`, `true`, 대소문자)가 명령마다 갈라졌다. 인자 읽기는 이 함수로만 한다.
     * @param index    읽을 인자의 자리입니다.
     * @param outValue 인자가 없으면 건드리지 않으므로(호출자의 뒤집기 기본값이 남는다) 미리 기본값을 넣어 두세요. 읽지 못하면 그대로 둡니다.
     * @return 인자가 없거나(기본값을 쓴다) 불리언으로 읽었으면 true, 있는데 읽지 못하면 false(사용법으로 거절)입니다.
     */
    [[nodiscard]] inline bool readOptionalBoolArgument( const vector<string>& listArgument, size_t index, bool& outValue )
    {
        return index >= listArgument.size() || StringUtil::tryParseBool( listArgument[index], outValue );
    }
} // namespace sw

namespace sw
{
    /**
     * @class DevCommandRegistrySubsystem
     * @brief 개발 명령의 레지스트리입니다(엔진 서비스 범위가 소유한다). 엔진 · 게임 · 키트 · 에디터 모듈이 등록하고 모듈을 내리기 전에 뺀다.
     * @details 명령은 자기 .cpp 에 `SW_DEV_COMMAND` 한 줄로 등록한다. 등록자는 링크 때 목록에만 달리고 모듈을 올리는 길이 붙인다(`DevCommandRegistrar`) — 정적 초기화 때는 서비스가 아직 없다.
     *          같은 이름의 둘째 등록은 경고와 함께 거절한다.
     *          등록 · 해제는 이미지 로더 스레드(정적 초기화)에서, 조회는 콘솔(게임 스레드)에서 오므로 등록 목록은 잠금 하나로 지킨다.
     *          명령 본문은 잠금 밖에서 부른다(찾은 등록 줄은 그 모듈이 내려가기 전까지 산다). 프레임마다 도는 경로가 아니다.
     */
    class SW_API DevCommandRegistrySubsystem final : public Subsystem
    {
    public:
        static constexpr MemoryTag   kSubsystemMemoryTag = MemoryTag::EngineMisc; ///< 할당 용도(`Subsystem::getSubsystemMemoryTag`)
        static constexpr const utf8* kSubsystemName      = "DevCommandRegistrySubsystem";

        DevCommandRegistrySubsystem();

        SubsystemInitResult initializeSubsystem() override { return SubsystemInitResult::Succeeded; }
        void                shutdownSubsystem() override {}
        const utf8*         getSubsystemName() const override { return kSubsystemName; }

        /**
         * @brief 쓸 자리 · 읽을 디스크 파일 인자를 읽습니다 - 절대 경로(시나리오의 `{out}/…`)만 받는다. 작업 폴더 상대 경로는 받지 않는다(R5 - 작업 폴더를 바꾸면 다른 곳을 썼다).
         * @return 절대 경로면 구분자를 `/` 로 맞춘 경로, 아니면 까닭을 담은 실패입니다. 명령이 모두 같은 입구로 읽는다.
         */
        [[nodiscard]] static expected<AbsolutePath, DevCommandFailure> readDiskPathArgument( string_view argument );
        /** @brief 개수 인자(프레임 수 · 초)를 읽습니다. 숫자만으로 된 1000000 이하의 값이면 true 입니다(부호 · 공백 · 소수는 받지 않는다). */
        [[nodiscard]] static bool readCountArgument( string_view argument, uint32& outValue );
        /**
         * @brief 정수 인자(초 · 번호 · 인원)를 [@p minValue, @p maxValue] 안에서 읽습니다. 명령마다 `parseInt` 뒤 범위를 손으로 비교하지 않고 이 입구로 읽는다.
         * @return 정수가 아니거나 범위 밖이면 false 이고(사용법으로 거절) @p outValue 는 그대로입니다. 위 끝이 없으면 `MathUtil::kMaxInt32` 를 넘긴다.
         */
        [[nodiscard]] static bool readIntArgument( string_view argument, int32 minValue, int32 maxValue, int32& outValue );
        /** @brief 실수 인자를 [@p minValue, @p maxValue] 안에서 읽습니다. NaN 은 범위 밖이다. 나머지는 `readIntArgument` 와 같다(위 끝이 없으면 `MathUtil::kMaxFloat`). */
        [[nodiscard]] static bool readFloatArgument( string_view argument, float32 minValue, float32 maxValue, float32& outValue );

        /** @brief 명령을 올립니다. 이름이 비었거나 이미 있으면 false 입니다. */
        [[nodiscard]] bool registerEntry( const DevCommandRegistration* pRegistration );
        /** @brief 명령을 뺍니다(없으면 아무 일도 없습니다). */
        void unregisterEntry( const DevCommandRegistration* pRegistration );
        /** @brief 이름(대소문자 무시)으로 명령을 찾습니다. */
        const DevCommandRegistration* findCommand( string_view name ) const;
        /** @brief @p command 의 본문을 부릅니다(씬을 도는 명령이면 순회 열쇠를 넘긴다). 본문의 결과 그대로입니다. */
        [[nodiscard]] static DevCommandResult run( const DevCommandRegistration& command, const vector<string>& listArgument );
        /**
         * @brief 나눈 줄 @p listToken(0 번은 명령 이름, `StringUtil::splitQuotedTokens`)의 인자로 @p command 를 부르고, 인자 사본을 지웁니다.
         * @details 인자에는 비밀(`net.ticketconnect` 의 비밀번호)이 들 수 있다. 콘솔과 시나리오 `<DevCommand>` 가 이 길로 불러 사본을 빠뜨리지 않는다. @p listToken 은 부른 쪽이 지운다.
         */
        [[nodiscard]] static DevCommandResult runTokens( const DevCommandRegistration& command, const vector<string>& listToken );
        /**
         * @brief 로그 · 출력 줄 · 입력 기록에 남길 명령 줄입니다. @p command 가 비밀로 밝힌 인자 자리(`_secretArgumentMask`)를 `***` 로 바꿉니다.
         * @details 비밀을 받는 명령(`net.ticketconnect`)의 줄을 그대로 남기면 로그 파일 · 크래시 묶음 · 버그 보고에 비밀번호가 실린다.
         *          사용법보다 낱말이 많으면(따옴표 없이 공백이 든 비밀번호) 첫 비밀 자리부터 모두 가린다. 비밀 자리가 없는 명령은 @p line 그대로다.
         */
        [[nodiscard]] static string makeMaskedLine( const DevCommandRegistration& command, string_view line );
        /** @brief @p prefix 로 시작하는(대소문자 무시) 명령 이름을 사전순으로 채웁니다. */
        void collectNames( string_view prefix, vector<string>& outListName ) const;
        /** @brief 등록된 명령 수입니다. */
        uint32 getCount() const;

    private:
        LockedRegistrationList<const DevCommandRegistration> _registration; ///< 이름은 대소문자를 무시하고, 이름 없는 등록은 거절한다(명령 실행은 잠금 밖)

        SW_SUBSYSTEM_SLOT( DevCommandRegistrySubsystem, Required );
    };
} // namespace sw

namespace sw
{
    /** @brief `SW_DEV_COMMAND` 가 두는 정적 등록자입니다. */
    using DevCommandRegistrar = ModuleEntryRegistrar<DevCommandRegistrySubsystem, const DevCommandRegistration*>;
} // namespace sw

// 개발 명령을 등록하지 못하는 번역 단위(에디터 MVVM View — 명령은 모델을 바꾼다)는 빌드가 SW_DEV_COMMAND_REGISTRATION=0 을 준다. 엔진은 그 까닭을 모른다.
#ifndef SW_DEV_COMMAND_REGISTRATION
    #define SW_DEV_COMMAND_REGISTRATION 1
#endif

#if !defined( SW_SHIPPING )

/**
 * @brief 개발 명령을 개발 전용 소스(DevFolders.json 의 `Dev/` · DevTools · GameFrameworkDev)에서 등록합니다(언리얼 `FAutoConsoleCommand` 처럼 기능 곁의 개발 폴더에 둔다).
 *        배포 구성에서 이 매크로는 컴파일 오류다 — 배포가 짓는 TU 에 개발 명령 본문을 둘 수 없다. 파일 이름으로 배포에서 빼지 않는다(`docs/agents/CppStyle.md "Build configuration switches"`).
 * @param varName 파일 안에서 유일한 이름 조각(변수 이름용)
 * @param pName   콘솔에 치는 이름(리터럴)
 * @param pUsage  사용법 한 줄
 * @param pHelp   설명 한 줄
 * @param pFunc   `DevCommandResult( const vector<string>& )` 본문
 */
    #define SW_DEV_COMMAND( varName, pName, pUsage, pHelp, pFunc )                                                                                        \
        SW_DEV_REGISTRATION_PATH_CHECK( "SW_DEV_COMMAND" );                                                                                               \
        static_assert( SW_DEV_COMMAND_REGISTRATION, "dev command " pName ": an MVVM View may not register dev commands - put it in the panel's Model/" ); \
        static const ::sw::DevCommandRegistration sw_devCommandRegistration_##varName{ pName, pUsage, pHelp, pFunc, nullptr };                            \
        static ::sw::DevCommandRegistrar          sw_devCommandRegistrar_##varName                                                                        \
        {                                                                                                                                                 \
            &sw_devCommandRegistration_##varName                                                                                                          \
        }

/**
 * @brief 비밀(비밀번호 · 토큰 · 티켓)을 받는 개발 명령을 등록합니다. 인자는 `SW_DEV_COMMAND` 와 같고 @p secretArgumentMask 는 가릴 인자 자리(`DevCommandRegistration::_secretArgumentMask`)입니다.
 */
    #define SW_DEV_SECRET_COMMAND( varName, pName, pUsage, pHelp, pFunc, secretArgumentMask )                                                                            \
        SW_DEV_REGISTRATION_PATH_CHECK( "SW_DEV_SECRET_COMMAND" );                                                                                                       \
        static_assert( SW_DEV_COMMAND_REGISTRATION, "dev command " pName ": an MVVM View may not register dev commands - put it in the panel's Model/" );                \
        static_assert( ( secretArgumentMask ) != 0, "dev command " pName ": a secret command names at least one secret argument" );                                      \
        static const ::sw::DevCommandRegistration sw_devCommandRegistration_##varName{ pName, pUsage, pHelp, pFunc, nullptr, nullptr, nullptr, ( secretArgumentMask ) }; \
        static ::sw::DevCommandRegistrar          sw_devCommandRegistrar_##varName                                                                                       \
        {                                                                                                                                                                \
            &sw_devCommandRegistration_##varName                                                                                                                         \
        }

/**
 * @brief 씬 전체를 도는 개발 명령을 등록합니다(`scene.tree` 처럼). 인자는 `SW_DEV_COMMAND` 와 같고 @p pFunc 는 `DevCommandResult( SceneIterationKey, const vector<string>& )` 입니다.
 */
    #define SW_DEV_SCENE_COMMAND( varName, pName, pUsage, pHelp, pFunc )                                                       \
        SW_DEV_REGISTRATION_PATH_CHECK( "SW_DEV_SCENE_COMMAND" );                                                              \
        static const ::sw::DevCommandRegistration sw_devCommandRegistration_##varName{ pName, pUsage, pHelp, nullptr, pFunc }; \
        static ::sw::DevCommandRegistrar          sw_devCommandRegistrar_##varName                                             \
        {                                                                                                                      \
            &sw_devCommandRegistration_##varName                                                                               \
        }

#else

    // 배포가 짓는 TU 에 개발 명령을 두면 컴파일되지 않는다 — 배포는 개발 전용 소스를 짓지 않으므로 바른 자리의 등록은 이 정의를 만나지 않는다.
    #define SW_DEV_COMMAND( varName, pName, pUsage, pHelp, pFunc )                            static_assert( false, "SW_DEV_COMMAND is a development registration: move it to a development-only source (a Dev/ folder of DevFolders.json, Test/, DevTools or GameFrameworkDev) - shipping does not build those" )
    #define SW_DEV_SECRET_COMMAND( varName, pName, pUsage, pHelp, pFunc, secretArgumentMask ) static_assert( false, "SW_DEV_SECRET_COMMAND is a development registration: move it to a development-only source (a Dev/ folder of DevFolders.json, Test/, DevTools or GameFrameworkDev) - shipping does not build those" )
    #define SW_DEV_SCENE_COMMAND( varName, pName, pUsage, pHelp, pFunc )                      static_assert( false, "SW_DEV_SCENE_COMMAND is a development registration: move it to a development-only source (a Dev/ folder of DevFolders.json, Test/, DevTools or GameFrameworkDev) - shipping does not build those" )

#endif
