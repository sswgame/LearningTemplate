/**
 * @file CommandLine.h
 * @brief 실행할 때 받은 커맨드라인 인자를 파싱하고 보관합니다(언리얼 FCommandLine).
 */
#pragma once
#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Log/Logger.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Registry/RegistrationChain.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include <variant>

namespace sw
{
    /**
     * @struct CommandLineDiskPath
     * @brief 디스크 경로 인자의 저장 형식입니다. 인자 표(`ArgumentList.xxx` 와 층마다의 `*ArgumentList.xxx`)에서 기본값을 `CommandLineDiskPath{}` 로 적은 줄이 이 형식이다.
     * @details `parse`는 상대 경로를 기동 때 받은 기준 폴더에 대해 한 번 절대화합니다. 이후 읽는 쪽은 항상 `AbsolutePath`를 받으므로,
     *          실행 중 작업 폴더가 바뀌어도 경로가 달라지지 않습니다.
     *          이 실행이 쓰는 파일 · 폴더를 받는 인자는 견본 값을 `makeOutput` 으로 적습니다. 폴더 없이 이름만 준 값(`-log-file=dbg.log`)은 `parse` 가 받은 산출물 폴더 아래의
     *          그 폴더로 풀립니다(실행 폴더 — 흔히 `Bin` — 에 산출물이 흩어지지 않는다). 폴더가 든 상대 · 절대 경로는 입력 인자와 같습니다.
     */
    struct CommandLineDiskPath
    {
        AbsolutePath _path;
        const utf8*  _pOutputFolder{ nullptr }; ///< 출력 인자의 산출물 폴더 아래 폴더. 입력 인자는 nullptr

        /** @brief 출력 인자의 견본 값입니다. */
        static CommandLineDiskPath makeOutput( const utf8* pFolderName ) { return CommandLineDiskPath{ AbsolutePath{}, pFolderName }; }
    };

    /** @brief 인자 하나의 저장 값입니다 — 표의 견본 값(`valueSample`)이 이 가운데 하나로 들어가 저장 타입을 정한다. */
    using CommandLineValue = std::variant<int32, bool, float32, string, CommandLineDiskPath, vector<string>, vector<CommandLineDiskPath>>;

    /** @brief 인자를 적으면 따라오는 실행 성격입니다(`CommandLineOption`). */
    enum class CommandLineRunMode : uint8
    {
        None,       /**< 없음 */
        Unattended, /**< `-unattended` 와 같은 자동화 실행이다(`CommandLine::isAutomatedRun`) — `-scenario` 가 그렇다 */
    };

    /** @brief 글 인자가 빈 값(`-key=`)을 받는지입니다(`CommandLineOption`). */
    enum class CommandLineTextRule : uint8
    {
        MayBeEmpty, /**< 받는다 — 빈 글은 "주지 않음" 이다(`CommandLine::readText`) */
        NonEmpty,   /**< `parse` 가 거절한다 — 적지 않은 것이 "전부" 를 뜻하는 인자가 쓴다(빈 셸 변수가 범위를 조용히 넓히지 않는다) */
    };

    /**
     * @struct CommandLineOption
     * @brief 층이 스스로 선언하는 명령줄 인자의 철자 · 범위입니다(언리얼 `FParse::Param` 을 쓰는 곳이 철자를 갖는 자리, 유니티 `Application.arguments` 를 읽는 쪽이 이름을 아는 자리).
     * @details 읽는 층이 이 값을 상수로 선언하고(`*Arguments::kName`), 등록은 호스트에 링크된 이미지가 `CommandLineOptionAutoRegister` 로 한다. 아래 층(Core)은 위 층의 인자를 모른다.
     *          철자는 정적 수명 글이고, 읽기는 철자로 찾는다 — 등록하지 않은 구성(배포의 개발 인자)에서는 "주지 않음" 이다.
     */
    struct CommandLineOption
    {
        const utf8*         _pSpelling; ///< 앞의 `-` 없는 명령줄 철자
        int32               _minValue;  ///< int32 인자가 받는 가장 작은 값(정수가 아닌 인자는 읽지 않는다)
        int32               _maxValue;  ///< int32 인자가 받는 가장 큰 값
        CommandLineRunMode  _runMode;
        CommandLineTextRule _textRule; ///< 글 인자가 빈 값을 받는지(글이 아닌 인자는 읽지 않는다)

        /** @brief 범위 없는 인자입니다. */
        constexpr explicit CommandLineOption( const utf8* pSpelling )
            : CommandLineOption( pSpelling, std::numeric_limits<int32>::min(), std::numeric_limits<int32>::max() )
        {
        }

        /** @brief 정수 인자 — @p minValue 이상 @p maxValue 이하(양 끝 포함)만 받는다. 밖의 값은 `parse` 가 거절한다. */
        constexpr CommandLineOption( const utf8* pSpelling, int32 minValue, int32 maxValue )
            : _pSpelling{ pSpelling }
            , _minValue{ minValue }
            , _maxValue{ maxValue }
            , _runMode{ CommandLineRunMode::None }
            , _textRule{ CommandLineTextRule::MayBeEmpty }
        {
        }

        /** @brief 적으면 @p runMode 의 실행 성격이 되는 인자입니다. */
        constexpr CommandLineOption( const utf8* pSpelling, CommandLineRunMode runMode )
            : _pSpelling{ pSpelling }
            , _minValue{ std::numeric_limits<int32>::min() }
            , _maxValue{ std::numeric_limits<int32>::max() }
            , _runMode{ runMode }
            , _textRule{ CommandLineTextRule::MayBeEmpty }
        {
        }

        /** @brief 글 인자 — 빈 값을 받는지를 @p textRule 로 정한다. */
        constexpr CommandLineOption( const utf8* pSpelling, CommandLineTextRule textRule )
            : _pSpelling{ pSpelling }
            , _minValue{ std::numeric_limits<int32>::min() }
            , _maxValue{ std::numeric_limits<int32>::max() }
            , _runMode{ CommandLineRunMode::None }
            , _textRule{ textRule }
        {
        }
    };

    /**
     * @struct CommandLineOptionAutoRegister
     * @brief 층이 자기 인자를 명령줄 표에 올리는 정적 등록자입니다(`GlobalVariableAutoRegister` 와 같은 침입형 사슬).
     * @details 호스트에 링크된 이미지(EngineDev · DevTools · Host/Server)의 정적 변수로만 둔다 — 그 이미지는 프로세스가 끝날 때까지 내려가지 않는다.
     *          사슬은 등록자를 빼지 않으므로 동적 모듈(Editor · 게임 모듈)이 선언하면 내려간 뒤에 끊긴 포인터가 남는다. 모듈이 읽는 인자는 아래 층이 선언한다.
     *          `CommandLine::initialize` 는 사슬을 걷지 않고 읽는다(`getHead`) — 몇 번을 불러도 같은 표가 되고, 단위 테스트의 지역 `CommandLine` 도 같은 인자를 받는다.
     *          Shipping 은 등록자를 가진 이미지(EngineDev · DevTools)를 링크하지 않아 그 인자는 "알 수 없는 인자" 로 거절된다.
     */
    struct SW_API CommandLineOptionAutoRegister
    {
        CommandLineOption                    _option;
        CommandLineValue                     _valueSample; ///< 저장 타입을 정하는 견본(값은 읽지 않는다)
        const CommandLineOptionAutoRegister* _pNext;

        /** @brief `getChain()` 사슬 앞에 붙습니다. 정적 초기화 계약: 사슬에 다는 일뿐이다. */
        CommandLineOptionAutoRegister( const CommandLineOption& option, CommandLineValue valueSample ) noexcept;

        /** @brief 복사를 금지합니다 — 사슬이 등록자의 주소를 든다. */
        CommandLineOptionAutoRegister( const CommandLineOptionAutoRegister& ) = delete;
        /** @brief 복사 대입을 금지합니다. */
        CommandLineOptionAutoRegister& operator=( const CommandLineOptionAutoRegister& ) = delete;

        /** @brief 표 줄이 부르는 판입니다. 글 견본(`""`)은 `string` 으로 정한다(`const char*` 는 variant 가 bool 로 받을 수 있다). */
        template <typename T>
        CommandLineOptionAutoRegister( const CommandLineOption& option, T valueSample ) noexcept
            : CommandLineOptionAutoRegister( option, makeSample( std::move( valueSample ) ) )
        {
        }

        /** @brief 등록된 사슬입니다. 읽는 쪽(`CommandLine::initialize`)은 비우지 않는다. */
        static RegistrationChain<CommandLineOptionAutoRegister>& getChain();

    private:
        template <typename T>
        static CommandLineValue makeSample( T valueSample )
        {
            if constexpr ( std::is_convertible_v<T, const utf8*> )
                return CommandLineValue{ string{ valueSample } };
            else
                return CommandLineValue{ std::move( valueSample ) };
        }
    };

    // ------------------------------------------------------------------------------
    // 1) CommandLineArgument — ArgumentList.xxx 에서 만드는 표준 키
    // ------------------------------------------------------------------------------
    /**
     * @enum CommandLineArgument
     * @brief 모든 구성(배포 포함)이 받는 표준 커맨드라인 인자의 열거형 식별자입니다.
     * @details 개발 도구 · 테스트 · 서버의 인자는 여기 없다 — 읽는 층이 `CommandLineOption` 으로 선언하고 `CommandLineOptionAutoRegister` 로 올린다
     *          (언리얼은 배포 구성에서 개발 명령줄을 `#if !UE_BUILD_SHIPPING` 으로 빼고, 여기는 그 인자를 가진 이미지를 링크하지 않아 "알 수 없는 인자" 로 거절한다).
     */
    enum class CommandLineArgument : uint8
    {
/** @brief ArgumentList.xxx 한 줄을 열거 멤버로 펼칩니다. */
#define SW_REGISTER_ARGUMENT( name, ... ) name,
#include "Core/CommandLine/ArgumentList.xxx"

#undef SW_REGISTER_ARGUMENT
        Count, /**< 등록된 인자의 총 개수 */
    };

    /**
     * @brief 표준 인자의 명령줄 철자(`ArgumentList.xxx` 줄의 첫 철자, 앞의 `-` 없이)입니다 — 열거값 순서의 표입니다.
     * @details 인자 글을 코드에서 만들어야 하는 쪽(테스트가 App 을 띄울 때)이 철자를 다시 적지 않게 한다. 정본은 `ArgumentList.xxx` 한 곳이다.
     */
    inline constexpr const utf8* kArrCommandLineArgumentSpelling[] = {
/** @brief 줄의 철자 목록(`...`)에서 첫 철자만 고릅니다. 철자가 하나뿐인 줄에서도 가변 인자가 비지 않게 뒤에 nullptr 를 붙여 부릅니다. */
#define SW_ARGUMENT_FIRST_SPELLING( first, ... )       first
#define SW_REGISTER_ARGUMENT( name, valueSample, ... ) SW_ARGUMENT_FIRST_SPELLING( __VA_ARGS__, nullptr ),
#include "Core/CommandLine/ArgumentList.xxx"

#undef SW_REGISTER_ARGUMENT
#undef SW_ARGUMENT_FIRST_SPELLING
    };

    /** @brief 정수 인자 하나가 받는 범위(양 끝 포함)입니다. */
    struct CommandLineArgumentRange
    {
        CommandLineArgument _argument;
        int32               _minValue;
        int32               _maxValue;
    };

    /** @brief 정수 인자의 범위 표(`ArgumentList.xxx` 끝의 `SW_ARGUMENT_RANGE` 줄)입니다. 없는 인자는 int32 전체를 받는다. */
    inline constexpr CommandLineArgumentRange kArrCommandLineArgumentRange[] = {
#define SW_REGISTER_ARGUMENT( ... )
#define SW_ARGUMENT_RANGE( name, minValue, maxValue ) CommandLineArgumentRange{ CommandLineArgument::name, minValue, maxValue },
#include "Core/CommandLine/ArgumentList.xxx"

#undef SW_ARGUMENT_RANGE
#undef SW_REGISTER_ARGUMENT
    };

    /**
     * @enum CommandLineValueForm
     * @brief 값 인자의 값을 어디에 적는지입니다(clang 옵션 종류 Joined · JoinedOrSeparate 와 같은 이름).
     * @details 엔진 인자는 `Joined` 하나다. 자식 프로세스에 넘길 인자를 철자로 거르는 쪽(`getOriginalArguments`)이 줄 하나를 인자 하나로 보기 때문이다.
     *          빌드 도구(ReflectionParser)는 CMake 가 `--input <파일>` 꼴로 넘겨 `JoinedOrSeparate` 를 쓴다.
     */
    enum class CommandLineValueForm : uint8
    {
        Joined,           /**< `-key=value` 만 받는다 */
        JoinedOrSeparate, /**< `-key=value` 와 `-key value`(값이 다음 인자) 둘 다 받는다 */
    };

    // ------------------------------------------------------------------------------
    // 2) CommandLine — initialize(등록) → parse → tryGetArgument
    // ------------------------------------------------------------------------------
    /**
     * @class CommandLine
     * @brief 커맨드라인 인자를 파싱해 타입별(variant) 값으로 보관합니다.
     */
    class SW_API CommandLine final
    {
        /** @brief 인자 하나의 현재 값 · 저장 타입 견본 · 파싱 여부입니다. */
        struct ArgumentRecord
        {
            CommandLineValue       _value;       ///< 목록 타입은 되풀이해 적은 값을 적은 순서대로 모으고, 나머지는 마지막 값이 남는다
            CommandLineValue       _valueSample; ///< 저장 타입을 정하는 견본(표의 `valueSample`). 값은 읽지 않는다
            const utf8*            _pSpelling;   ///< 층이 등록한 인자(`CommandLineOption`)의 철자. 핵심 표 · `addArgument` 로 더한 인자는 nullptr
            int32                  _minValue;    ///< int32 인자가 받는 가장 작은 값(`kArrCommandLineArgumentRange` · `CommandLineOption`)
            int32                  _maxValue;    ///< int32 인자가 받는 가장 큰 값
            uint8                  _bParsed        : 1;
            uint8                  _bSeparateValue : 1; ///< `CommandLineValueForm::JoinedOrSeparate` 로 등록했다
            uint8                  _bUnattendedRun : 1; ///< 적으면 자동화 실행이다(`CommandLineRunMode::Unattended`)
            uint8                  _bNonEmptyText  : 1; ///< 빈 글을 거절한다(`CommandLineTextRule::NonEmpty`)
            [[maybe_unused]] uint8 _reserved       : 4;

            /**
             * @brief 값을 비우고 플래그를 끕니다.
             * @details 헤더에 둡니다. `addArgument` 가 템플릿이라 호출하는 쪽 TU 에서 이 생성자를 찾기 때문입니다. .cpp 에 두면
             *          Engine.dll 에서 내보내야만 링크됩니다.
             */
            ArgumentRecord()
                : _value{}
                , _valueSample{}
                , _pSpelling{ nullptr }
                , _minValue{ std::numeric_limits<int32>::min() }
                , _maxValue{ std::numeric_limits<int32>::max() }
                , _bParsed{ SW_FALSE }
                , _bSeparateValue{ SW_FALSE }
                , _bUnattendedRun{ SW_FALSE }
                , _bNonEmptyText{ SW_FALSE }
                , _reserved{ 0 } {}

            /**
             * @brief `-key` 처럼 값 없이 적을 수 있는 인자인지 확인합니다.
             * @details 그럴 수 있는 것은 bool 뿐입니다. 값 없는 `-dx12` 는 "true" 라는 뜻이 되지만, 값 없는 `-W` 나
             *          `-gv_stressTestMeshes` 에는 그런 뜻이 없습니다. 판단은 타입이 합니다(별도 칸을 두지 않습니다) — 값을 빠뜨린
             *          `-gv_stressTestMeshes` 를 받아 주면 int32 항목에 bool 이 들어가고, `readValue` 의 `get_if<int32>` 가 nullptr 을
             *          반환해 경고 한 줄 없이 아무 일도 일어나지 않습니다.
             */
            bool isFlagArgument() const { return std::holds_alternative<bool>( _valueSample ); }
        };

    public:
        /** @brief 빈 인자 맵으로 둡니다. */
        CommandLine() = default;
        /** @brief 인자 맵을 해제합니다. */
        ~CommandLine() = default;
        /** @brief 복사를 금지합니다. */
        CommandLine( const CommandLine& ) = delete;
        /** @brief 복사 대입을 금지합니다. */
        CommandLine& operator=( const CommandLine& ) = delete;
        /** @brief 이동 생성을 금지합니다. */
        CommandLine( CommandLine&& ) = delete;
        /** @brief 이동 대입을 금지합니다. */
        CommandLine& operator=( CommandLine&& ) = delete;

        /** @brief 표준 인자의 첫 명령줄 철자(`"scenario"`)입니다. 앞의 `-` 는 붙어 있지 않다. */
        [[nodiscard]] static constexpr const utf8* getArgumentSpelling( CommandLineArgument argument )
        {
            return kArrCommandLineArgumentSpelling[static_cast<size_t>( argument )];
        }

        /** @brief 정수 인자 @p argument 가 받는 범위입니다. 범위 표에 없으면 int32 전체입니다. */
        [[nodiscard]] static constexpr CommandLineArgumentRange getArgumentRange( CommandLineArgument argument )
        {
            for ( const CommandLineArgumentRange& range : kArrCommandLineArgumentRange )
            {
                if ( range._argument == argument )
                    return range;
            }
            return CommandLineArgumentRange{ argument, std::numeric_limits<int32>::min(), std::numeric_limits<int32>::max() };
        }

        /**
         * @brief ArgumentList.xxx 를 읽어 모든 구성의 인자를 등록하고, 이어서 층이 올린 인자(`CommandLineOptionAutoRegister` 사슬)를 붙입니다.
         * @details 핵심 표의 등록 순서는 그 파일의 줄 순서이고, `CommandLineArgument` 열거 멤버도 같은 파일에서 같은 순서로 만들어집니다.
         *          그래서 열거값이 곧 `_listArgument` 인덱스입니다. 그 일치를 줄마다 assert 하므로, 열거형으로 조회할 때는 이름을
         *          만들지도 해시하지도 않습니다. 층이 올린 인자는 그 뒤에 붙고 철자로 찾는다. 표와 앞 `parse` 의 결과(원본 인자 · 거절 이유 · 보류한 `gv_` 값 · 단계 변수)를 먼저 비우므로 몇 번을 불러도 같은 표가 됩니다. 다만 그 전에
         *          `addArgument` 로 넣어 둔 커스텀 인자는 함께 사라집니다.
         */
        void initialize();
        /** @brief 파싱 결과는 프로세스가 끝날 때까지 쓰므로 할 일이 없습니다. */
        void shutdown() {}

        /**
         * @brief main 함수가 받은 UTF-8 인자 목록을 파싱합니다(Linux 또는 표준 C++).
         * @param argc 인자 개수
         * @param pPpArgv 문자열 포인터 배열(UTF-8)
         * @param baseFolder 디스크 경로 인자(`CommandLineDiskPath`)의 상대 경로 기준 - 기동 때 한 번 정한 폴더다.
         * @details 틀린 인자(모르는 이름 · 빠진 값 · 정수 아닌 정수 · 빈 경로 · `NonEmpty` 인자의 빈 글)는 값을 추측해 넣지 않고 `getParseErrors` 에 모은다 - 호스트가 기동을 멈춘다.
         *          `@파일` 인자는 응답 파일이다. 줄 하나가 인자 하나이고(빈 줄은 건너뜀), 줄 전체를 `"…"` 로 감쌌으면 따옴표를 떼고 `\"` · `\\` 를 푼다.
         *          clang · MSVC 의 공백 나누기는 따르지 않는다. CMake 가 쓰는 줄은 공백 있는 경로와 `-DTAG="Tool"` 같은 따옴표를 그대로 담기 때문이다.
         *          상대 경로는 @p baseFolder 기준이고, 응답 파일 안의 `@` 줄은 다시 펼치지 않는다. 읽는 함수(`setResponseFileReader`)가 없으면 `@` 인자를 거절한다.
         *          @p outputFolder 는 이름만 받은 출력 인자(`CommandLineDiskPath::makeOutput`)의 뿌리(`ProcessRoots::_output`)입니다. 이 파일은 `ProcessRoots` 보다 낮은 층이라
         *          받아서 씁니다. 비면 @p baseFolder 기준입니다(출력 인자를 선언하지 않는 도구 · 단위 테스트).
         */
        void parse( int32 argc, utf8* pPpArgv[], const AbsolutePath& baseFolder, const AbsolutePath& outputFolder = {} );

        /** @brief main 함수가 받은 UTF-16 인자 목록을 파싱합니다(Windows). 나머지는 UTF-8 판과 같습니다. */
        void parse( int32 argc, utf16* pPpArgv[], const AbsolutePath& baseFolder, const AbsolutePath& outputFolder = {} );

        /** @brief 응답 파일 하나를 글로 읽는 함수입니다. 못 읽으면 false 입니다. */
        using ResponseFileReader = bool ( * )( const AbsolutePath& filePath, string& outText );
        /**
         * @brief `@파일` 을 읽을 함수를 겁니다. 걸지 않으면 `parse` 가 `@` 인자를 거절한다.
         * @details 명령줄(층 6)은 파일 층(`FileUtil`, 층 8)보다 아래라 직접 읽지 못한다. LLVM `cl::ExpandResponseFiles` 가 파일 시스템을 인자로 받는 것과 같은 자리다.
         *          개발 구성의 엔진 기동(시나리오 체인의 목록은 Windows 명령줄 한도 32,767 글자를 넘는다)과 빌드 도구(ReflectionParser)가 건다. 배포 구성은 걸지 않는다.
         */
        void setResponseFileReader( ResponseFileReader pReader ) { _pResponseFileReader = pReader; }

        /**
         * @brief 엔진이 서기 전(명령줄 표가 없을 때) 플래그 인자 @p option 이 켜져 적혔는지 봅니다 - `parse` 와 같은 규칙(앞 하이픈 떼기 · `=값` · 철자는 인자를 선언한 표)이다.
         * @details 서비스 호스트처럼 기동 전에 갈라야 하는 쪽이 글자를 따로 비교하지 않게 한다(`"--service"` 한 철자만 받던 결함). 철자만 보므로 등록하지 않은 구성에서도 적히면 true 다 —
         *          그 인자를 읽는 코드는 그 구성에 없거나, 있어도 `parse` 가 같은 줄을 모르는 인자로 거절해 기동이 멈춘다.
         */
        [[nodiscard]] static bool isFlagGivenBeforeParse( int32 argc, utf8* pPpArgv[], const CommandLineOption& option );
        /**
         * @brief 엔진이 서기 전 값 인자 @p option 의 값(`-key=값`)을 찾습니다 — `isFlagGivenBeforeParse` 와 같은 철자 규칙이다.
         * @details 엔진보다 앞에서 갈라야 하는 플랫폼 진입점(`AndroidMain` 의 `-fileserve` — 첫 팩을 읽기 전에 콘텐츠 소스를 건다)이 쓴다.
         * @return 적혔으면 그 값이다(값 없이 적었으면 빈 글 — 그 판단은 부른 쪽이 한다. `parse` 도 같은 줄을 오류로 모은다). 안 적혔으면 nullopt.
         */
        [[nodiscard]] static optional<string> findValueBeforeParse( int32 argc, utf8* pPpArgv[], const CommandLineOption& option );

        /** @brief `parse` 가 거절한 인자의 이유(한 줄씩)입니다. 비어 있지 않으면 기동을 멈춘다(`CommandLineSubsystem`). */
        [[nodiscard]] const vector<string>& getParseErrors() const { return _listParseError; }

        /**
         * @brief 문자열 키로 파싱된 인자 값을 찾습니다.
         * @tparam T 가져올 값의 타입(bool, 정수, 부동소수, sw::string, string_view)
         * @param key 등록된 명령줄 철자(예: "W", "lang"). 앞의 하이픈은 파싱할 때 제거하므로 **조회 키에는 붙이지
         *            않습니다.** `"--W"` 로는 찾지 못합니다. 열거자 이름("WIDTH")은 키가 아닙니다.
         * @param outValue 찾은 값을 받을 변수
         * @return 키가 있고 타입 변환에 성공하면 true. 정수 값이 @p T 의 범위 밖이면 false 이고 @p outValue 는 그대로다
         */
        template <typename T>
        bool tryGetArgument( string_view key, T& outValue ) const;

        /**
         * @brief 미리 정의된 열거값으로 파싱된 인자 값을 빠르게 찾습니다.
         * @tparam T 가져올 값의 타입
         * @param argument 찾을 표준 인자의 열거값
         * @param outValue 찾은 값을 받을 변수
         * @return 키가 있고 타입 변환에 성공하면 true
         */
        template <typename T>
        bool tryGetArgument( CommandLineArgument argument, T& outValue ) const;

        /** @brief 글 인자 @p argument 를 읽어 @p outValue 에 둡니다. 적지 않았거나 빈 글(`-key=`)이면 false 다 — 빈 경로 · 이름을 "주지 않음" 으로 치는 읽기 하나. */
        [[nodiscard]] bool readText( CommandLineArgument argument, string& outValue ) const { return tryGetArgument( argument, outValue ) && outValue.empty() == false; }

        /** @brief 글 인자 @p argument 가 비지 않게 적혔으면 true 입니다(`readText` 의 값을 버리는 판). */
        [[nodiscard]] bool isTextGiven( CommandLineArgument argument ) const
        {
            string value;
            return readText( argument, value );
        }

        /**
         * @brief 인자 @p key(표준 인자 · 철자 · 층이 선언한 `CommandLineOption`)가 적혔으면 @p inoutValue 를 그 값으로 덮고, 안 적었으면 호출자가 둔 값을 그대로 둡니다(호출자의 초기값이 기본값이다).
         * @details 값 형식은 등록 때 검사돼 적힌 값이 읽히지 않는 경우는 없다. 읽기 결과를 `(void)` 로 버리던 "적었으면 덮기" 줄의 이름 붙은 판이다.
         */
        template <typename TKey, typename T>
        void overrideIfGiven( const TKey& key, T& inoutValue ) const
        {
            (void)tryGetArgument( key, inoutValue ); // 안 적었으면 false 이고 값은 그대로다
        }

        /** @brief 철자 @p key 로 찾는 `isFlagGiven` 입니다(`addArgument` 로 더한 인자, 언리얼 `FParse::Param`). */
        [[nodiscard]] bool isFlagGiven( string_view key ) const
        {
            bool bGiven = false;
            return tryGetArgument( key, bGiven ) && bGiven;
        }

        /**
         * @brief 그 인자가 커맨드라인에 실제로 적혔는지 반환합니다.
         * @details `tryGetArgument` 로는 알 수 없습니다. 기본값이 있는 인자는 적지 않아도 true 를 반환하기 때문입니다. "설정 파일
         *          기본값보다 커맨드라인이 우선" 같은 판단에는 이 함수가 필요합니다(안 그러면 `EngineConfig` 의 백엔드 기본값이
         *          `-gv_rhiBackend` 를 조용히 덮어씁니다).
         */
        bool isArgumentProvided( string_view key ) const;

        /** @brief 표준 인자가 커맨드라인에 실제로 적혔는지 반환합니다. */
        bool isArgumentProvided( CommandLineArgument argument ) const;

        /** @brief bool 인자 @p argument 가 켜져 적혔으면 true 입니다. 안 적혔거나 `=false` 로 적혔으면 false 다. */
        [[nodiscard]] bool isFlagGiven( CommandLineArgument argument ) const
        {
            bool bGiven = false;
            return tryGetArgument( argument, bGiven ) && bGiven;
        }

        // 층이 선언한 인자(`CommandLineOption`)로 읽는 짝입니다 — 철자로 찾는다. 이 구성이 등록하지 않은 인자(배포의 개발 인자)는 "주지 않음" 이다.

        /** @brief 층이 선언한 인자 @p option 의 값을 읽습니다(`tryGetArgument( string_view, T& )` 와 같다). */
        template <typename T>
        bool tryGetArgument( const CommandLineOption& option, T& outValue ) const
        {
            return tryGetArgument( string_view{ option._pSpelling }, outValue );
        }

        /** @brief 글 인자 @p option 을 읽어 @p outValue 에 둡니다. 적지 않았거나 빈 글이면 false 다. */
        [[nodiscard]] bool readText( const CommandLineOption& option, string& outValue ) const { return tryGetArgument( option, outValue ) && outValue.empty() == false; }

        /** @brief 글 인자 @p option 이 비지 않게 적혔으면 true 입니다. */
        [[nodiscard]] bool isTextGiven( const CommandLineOption& option ) const
        {
            string value;
            return readText( option, value );
        }

        /** @brief bool 인자 @p option 이 켜져 적혔으면 true 입니다. */
        [[nodiscard]] bool isFlagGiven( const CommandLineOption& option ) const { return isFlagGiven( string_view{ option._pSpelling } ); }

        /** @brief @p option 이 커맨드라인에 실제로 적혔으면 true 입니다. */
        bool isArgumentProvided( const CommandLineOption& option ) const { return isArgumentProvided( string_view{ option._pSpelling } ); }

        /**
         * @brief 자동화 실행(`-unattended` 또는 `-scenario`)이면 true 입니다 — 사람이 지켜보지 않고 사람의 사용자 설정 · 세이브 · 상태 폴더를 읽지도 쓰지도 않는 실행의 판정 하나입니다.
         * @details 사용자 설정의 무인 자리(`UserSettingsSubsystem`) · 사용자 데이터 뿌리 격리(`AutomationUserDataSubsystem`) · 어서트 대화상자 · 스플래시가 같은 판정을 쓴다(언리얼 `FApp::IsUnattended`).
         *          `-unattended` 말고는 인자가 `CommandLineRunMode::Unattended` 로 스스로 밝힌다(`-scenario`) — 핵심 표가 위 층의 인자를 모른다.
         *          전역 변수로 켜는 실행(`-gv_profileFrames`)을 사람 없이 돌리는 쪽은 `-unattended` 를 함께 준다(에디터 Test Runner 의 자식 실행처럼).
         *          변수 이름으로 따로 가르지 않는다 — 이름을 바꾸면 판정이 조용히 빠졌다. 창을 화면 밖에 그리는 판정(`MainWindowSubsystem::shouldRenderOffScreen`)은 `-unattended` 만 본다.
         */
        bool isAutomatedRun() const;

        /**
         * @brief 받는 인자의 목록(`-help` 가 찍는 글)을 만듭니다 — 줄마다 표(ArgumentList.xxx 와 층이 올린 인자)의 철자와 값 모양(`-key` · `-key=<int>` …)입니다.
         * @details 목록은 표에서 만든다(손으로 쓴 도움말이 표와 어긋나지 않는다). 층이 올린 인자는 철자순이다.
         */
        string makeUsageText() const;

        /**
         * @brief 인자를 추가합니다.
         * @tparam T 저장 타입. 값을 반드시 적어야 하는지도 이것으로 정해집니다. `bool` 이면 `-key` 만 적을 수 있고(그때
         *         true), 나머지는 `-key=value` 를 요구합니다(`ArgumentRecord::isFlagArgument`).
         * @param listAlias 이 인자를 부르는 이름들. 하나라도 이미 쓰이고 있으면 아무것도 넣지 않습니다.
         * @param valueSample 저장 타입을 정하는 견본 값(값 자체는 쓰이지 않는다 — 주지 않은 인자는 `tryGetArgument` 가 false). 목록 타입이면 되풀이한 값을 모은다.
         * @param valueForm 값을 다음 인자로도 받는지입니다. bool 인자는 다음 인자를 값으로 가져가지 않는다.
         * @return 넣었으면 true 이고 그 항목은 `_listArgument` 의 끝이다
         */
        template <typename T>
        bool addArgument( const std::initializer_list<string_view>& listAlias, T valueSample, CommandLineValueForm valueForm = CommandLineValueForm::Joined );
        /** @brief `initialize` 가 줄마다 부릅니다 — 다음 등록이 열거값 @p expected 자리인지 단언합니다(단언을 줄마다 펼치지 않으려고 함수로 둔다). */
        void assertRegistrationOrder( CommandLineArgument expected, const utf8* pName ) const;

        /**
         * @brief 아직 등록된 인자가 없어 보류해 둔 `gv_` 값을 찾습니다.
         * @details 커맨드라인은 모듈(EditorModule · SWGame)이 로드되기 전에 파싱됩니다. 그래서 모듈이 선언하는 전역 변수의
         *          값은 파싱 시점에 갈 곳이 없습니다. 버리는 대신 여기에 남겨 두고, 모듈이 나중에 등록할 때
         *          `GlobalVariableManager` 가 꺼내 씁니다.
         */
        [[nodiscard]] bool tryGetPendingGlobalValue( string_view name, string& outValue ) const;

        /**
         * @brief 그 전역 변수를 명령줄이 실제로 줬는지 반환합니다.
         * @details 등록된 변수(Engine 전역 변수)와 보류된 변수(모듈 것)를 둘 다 묻는다. `tryGetPendingGlobalValue` 는 보류표만 보므로
         *          Engine 변수를 놓친다 — "명령줄 값이 저장된 값을 이긴다" 같은 판단은 이 함수로 한다.
         */
        bool isGlobalVariableProvided( string_view name ) const;
        /**
         * @brief 자동화 단계의 `<Launch>` 변수 이름을 그 단계의 명령줄로 둡니다 — `isGlobalVariableProvided` 가 참이 되어, 게임을 다시 세울 때의 사용자 설정 적용이 그 값을 덮지 않는다.
         * @details 체인의 둘째 단계부터는 `<Launch>` 를 실행 중에 걸므로 명령줄 표에 없다. 표시하지 않으면 설정에 묶인 변수(`gv_displayOutput` — display.hdr)가 재시작에서 설정 기본값으로 돌아간다
         *          (언리얼 콘솔 변수의 SetByCommandline 이 SetByGameSetting 을 이기는 것과 같은 순서). 단계마다 통째로 바꾼다 — 빈 목록이면 지운다.
         */
        void setStageGlobalVariables( vector<string> listName ) { _listStageGlobal = std::move( listName ); }

        /** @brief 보류 중인 `gv_` 키 이름을 모두 반환합니다(오타 진단용). */
        vector<string> collectPendingGlobalNames() const;

        /** @brief `parse` 가 받은 원본 인자(프로그램 이름 제외, UTF-8, 적은 순서 그대로, `@파일` 은 그 안의 줄로 펼친 것)입니다. 재현 명령처럼 해석 전 글이 필요한 쪽이 읽습니다. */
        const vector<string>& getOriginalArguments() const { return _listOriginalArgument; }

        /**
         * @brief 인자 한 줄(`-key=value` · `--key` · `key=value`)의 이름입니다 — 앞뒤 공백, `=` 뒤, 앞의 `-` 를 뗀 것(`key`).
         * @details `parse` 가 이름을 얻는 규칙 그대로입니다(`parse` 도 이것을 부른다). 원본 인자(`getOriginalArguments`)에서 이름을 가려내는 쪽(자식 프로세스에 넘길 인자 거르기,
         *          재현 명령)이 `find( '=' )` · 하이픈 떼기를 따로 적으면 공백 · 빈 키 처리가 파서와 어긋난다. 등록된 이름인지는 보지 않습니다.
         */
        [[nodiscard]] static string_view getArgumentName( string_view argumentLine );
        /** @brief 엔진이 서기 전 @p option 이 적힌 첫 줄(앞뒤 공백을 뗀 글)입니다. 없으면 빈 값이다 — `isFlagGivenBeforeParse` · `findValueBeforeParse` 의 찾기 하나. */
        [[nodiscard]] static optional<string_view> findLineBeforeParse( int32 argc, utf8* pPpArgv[], const CommandLineOption& option );

    private:
        /** @brief 보류표에 담을 키의 접두어입니다. 이것으로 시작하는 미등록 키만 남깁니다. */
        static constexpr const utf8* kGlobalVariablePrefix = "gv_";
        /** @brief 두 `parse` 의 몸통입니다. argv 를 원본 인자(UTF-8)에 더하고 응답 파일을 펼쳐 차례로 파싱한다. */
        template <typename TChar>
        void parseArgv( int32 argc, TChar* pPpArgv[], const AbsolutePath& baseFolder );
        /** @brief 응답 파일 @p filePath 의 줄들을 @p outListArgument 에 더합니다. 못 읽으면 `_listParseError` 에 이유를 더합니다. */
        void appendResponseFileArguments( string_view filePath, const AbsolutePath& baseFolder, vector<string>& outListArgument );
        /**
         * @brief 인자 한 줄(예: "--width=1280", "-fullscreen")을 파싱해 표에 반영합니다. 거절하면 `_listParseError` 에 이유를 더합니다.
         * @param pNextArgument 다음 인자(없으면 nullptr) — `JoinedOrSeparate` 인자가 `=` 없이 적혔으면 이것이 값이다.
         * @return 다음 인자를 값으로 가져갔으면 true
         */
        bool parseArgumentLine( string_view argumentLine, const string* pNextArgument, const AbsolutePath& baseFolder );

        /** @brief 층이 선언한 인자 하나를 표에 올립니다(`initialize` 가 사슬마다 부른다). 철자가 이미 쓰이고 있으면 단언하고 올리지 않는다. */
        void addOption( const CommandLineOptionAutoRegister& autoRegister );

        /** @brief 등록된 명령줄 철자로 인자를 찾습니다. 없으면 nullptr 입니다. */
        const ArgumentRecord* findArgument( string_view key ) const;

        /** @brief 열거값을 `_listArgument` 인덱스로 바로 씁니다(initialize 가 그 일치를 보장합니다). */
        const ArgumentRecord* findArgument( CommandLineArgument argument ) const;

        /** @brief 인자 값을 등록된 기본값의 타입에 맞춰 변환해 넣습니다. 변환하지 못하면 `ErrorType::InvalidArgument`(대상은 받은 값)이고 값을 바꾸지 않는다. */
        [[nodiscard]] static expected<void> trySetValue( ArgumentRecord& argument, string_view newValue, const AbsolutePath& baseFolder, const AbsolutePath& outputFolder );

        /** @brief 도움말 한 줄(철자들과 값 모양)을 @p inoutText 에 붙입니다. */
        static void appendUsageLine( string& inoutText, const std::initializer_list<string_view>& listAlias, const ArgumentRecord& argument );

        /**
         * @brief 파싱된 값(없으면 기본값)을 요청한 타입으로 꺼냅니다.
         * @details 저장 타입은 넷(bool · int32 · float32 · string)뿐이므로, 요청 타입 T 를 그중 하나로 대응시킨 뒤 variant 에서
         *          한 번만 꺼냅니다.
         */
        template <typename T>
        [[nodiscard]] static bool readValue( const ArgumentRecord& argument, T& outValue );

    private:
        vector<ArgumentRecord> _listArgument;
        /** @brief 명령줄 철자 → `_listArgument` 인덱스입니다. 기본 해시가 transparent 라 string_view 로 할당 없이 조회됩니다. */
        unordered_map<string, uint32> _mapArgument;
        /** @brief 등록된 인자가 없어 보류해 둔 `gv_` 키 → 값입니다. 모듈이 나중에 선언할 때 꺼내 씁니다. */
        unordered_map<string, string> _mapPendingGlobal;
        /** @brief `parse` 가 받은 원본 인자입니다(`getOriginalArguments`). `initialize` 가 비웁니다. */
        vector<string> _listOriginalArgument;
        /** @brief `parse` 가 거절한 인자의 이유입니다(`getParseErrors`). `initialize` 가 비웁니다. */
        vector<string> _listParseError;
        /** @brief 지금 자동화 단계의 `<Launch>` 변수 이름입니다(`setStageGlobalVariables`). */
        vector<string> _listStageGlobal;
        /** @brief `@파일` 을 읽는 함수입니다(`setResponseFileReader`). 없으면 `@` 인자를 거절한다. */
        ResponseFileReader _pResponseFileReader{ nullptr };
        /** @brief 이름만 받은 출력 인자의 뿌리입니다(`parse`). */
        AbsolutePath _outputFolder{};

        SW_SUBSYSTEM_SLOT( CommandLine, Required, HostOnly );
    };

    template <typename T>
    bool CommandLine::readValue( const ArgumentRecord& argument, T& outValue )
    {
        static_assert( std::is_same_v<T, bool> || std::is_integral_v<T> || std::is_floating_point_v<T> || std::is_same_v<T, string> || std::is_same_v<T, string_view> || std::is_same_v<T, AbsolutePath> ||
                           std::is_same_v<T, vector<string>> || std::is_same_v<T, vector<AbsolutePath>>,
                       "커맨드라인 값은 bool·정수·부동소수·string·string_view·AbsolutePath(디스크 경로 인자)·vector<string>·vector<AbsolutePath>(목록 인자) 로만 꺼낼 수 있습니다" );

        if ( argument._bParsed == SW_FALSE )
            return false;
        const CommandLineValue* pTargetValue = &argument._value;

        // 디스크 경로 인자만 형식으로 꺼낸다 — 글 인자는 절대 경로라고 말할 수 없다.
        if constexpr ( std::is_same_v<T, AbsolutePath> )
        {
            const CommandLineDiskPath* pDiskPath = std::get_if<CommandLineDiskPath>( pTargetValue );
            if ( pDiskPath == nullptr )
                return false;
            outValue = pDiskPath->_path;
            return true;
        }
        else if constexpr ( std::is_same_v<T, vector<string>> )
        {
            const vector<string>* pList = std::get_if<vector<string>>( pTargetValue );
            if ( pList == nullptr )
                return false;
            outValue = *pList;
            return true;
        }
        else if constexpr ( std::is_same_v<T, vector<AbsolutePath>> )
        {
            const vector<CommandLineDiskPath>* pList = std::get_if<vector<CommandLineDiskPath>>( pTargetValue );
            if ( pList == nullptr )
                return false;
            outValue.clear();
            outValue.reserve( pList->size() );
            for ( const CommandLineDiskPath& diskPath : *pList )
            {
                outValue.push_back( diskPath._path );
            }
            return true;
        }
        else
        {
            // 요청 타입 → 저장 타입. bool 을 먼저 걸러야 한다(bool 도 정수 타입이다).
            using StoredType = std::conditional_t<std::is_same_v<T, bool>, bool,
                                                  std::conditional_t<std::is_integral_v<T>, int32,
                                                                     std::conditional_t<std::is_floating_point_v<T>, float32, string>>>;

            // 경로 인자는 절대 경로 글로 꺼낸다(저장 형식만 다르다).
            if constexpr ( std::is_same_v<StoredType, string> )
            {
                const CommandLineDiskPath* pDiskPath = std::get_if<CommandLineDiskPath>( pTargetValue );
                if ( pDiskPath != nullptr )
                {
                    outValue = T{ pDiskPath->_path.str() };
                    return true;
                }
            }

            const StoredType* pStoredValue = std::get_if<StoredType>( pTargetValue );
            if ( pStoredValue == nullptr )
                return false;

            if constexpr ( std::is_same_v<T, string> || std::is_same_v<T, string_view> )
            {
                outValue = T{ *pStoredValue };
            }
            else if constexpr ( std::is_same_v<StoredType, int32> )
            {
                // 요청 형식에 들지 않는 값은 거절한다. 잘라 넣으면 `-x=300` 이 uint8 에서 44 가 되고 읽는 쪽은 성공으로 본다.
                const int64 storedValue = *pStoredValue;
                if ( storedValue < static_cast<int64>( std::numeric_limits<T>::min() ) )
                    return false;
                if ( storedValue > 0 && static_cast<uint64>( storedValue ) > static_cast<uint64>( std::numeric_limits<T>::max() ) )
                    return false;
                outValue = static_cast<T>( storedValue );
            }
            else
            {
                outValue = static_cast<T>( *pStoredValue );
            }

            return true;
        }
    }

    template <typename T>
    bool CommandLine::tryGetArgument( string_view key, T& outValue ) const
    {
        const ArgumentRecord* pArgument = findArgument( key );
        if ( pArgument == nullptr )
            return false;

        return readValue( *pArgument, outValue );
    }

    template <typename T>
    bool CommandLine::tryGetArgument( const CommandLineArgument argument, T& outValue ) const
    {
        const ArgumentRecord* pArgument = findArgument( argument );
        if ( pArgument == nullptr )
            return false;

        return readValue( *pArgument, outValue );
    }

    template <typename T>
    bool CommandLine::addArgument( const std::initializer_list<string_view>& listAlias, T valueSample, const CommandLineValueForm valueForm )
    {
        // 먼저 모두 검사한다. 겹치는 이름을 만난 즉시 돌아가면 그 앞에서 이미 넣은 별칭들이 끝내 만들어지지
        // 않는 인덱스를 가리킨 채 남고, 그 별칭으로 조회하면 _listArgument 범위 밖을 읽는다.
        for ( string_view alias : listAlias )
        {
            if ( ContainerUtil::find( _mapArgument, alias ) != _mapArgument.end() )
            {
                SW_LOG_ASSERT( false, "%# is already in use", alias );
                return false;
            }
        }

        ArgumentRecord argument{};
        argument._valueSample    = std::move( valueSample );
        argument._bSeparateValue = valueForm == CommandLineValueForm::JoinedOrSeparate ? SW_TRUE : SW_FALSE;

        const uint32 newArgumentIndex = static_cast<uint32>( _listArgument.size() );
        _listArgument.push_back( std::move( argument ) );
        for ( string_view alias : listAlias )
        {
            _mapArgument.emplace( string{ alias }, newArgumentIndex );
        }
        return true;
    }
} // namespace sw
