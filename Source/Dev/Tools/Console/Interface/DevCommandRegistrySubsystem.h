/**
 * @file DevCommandRegistrySubsystem.h
 * @brief 개발 명령(치트, 디버그 명령) 레지스트리와 `SW_DEV_COMMAND` 를 정의합니다.
 * @details DevTools 에 있어 배포 구성에는 이 헤더도 레지스트리도 없다(언리얼 `IConsoleManager` 의 명령이 `ALLOW_CONSOLE` 로 빠지는 자리 — 여기는 include 자체를 막는다).
 *          명령 본문은 개발 전용 소스(DevFolders.json 의 `Dev/` · DevTools · GameFrameworkDev · 테스트)에만 둔다. 런타임 소스가 include 하면 타깃 가드가 멈춘다.
 *          엔진 기능의 명령은 공개 API 만 쓰면 `Dev/Tools/Commands`(화면이 있어야 하는 것은 `Dev/Tools/Client`)에 둔다. 파일 안 상태나 파일 안 함수(HUD 섹션 · 감시 값과 같이 쓰는 것)를
 *          쓰는 명령만 그 기능의 `.cpp` 에 남는다 — 명령 하나 때문에 공개 API 를 늘리지 않는다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/SourcePathUtil.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/Registry/RegistrationList.h"
#include "Core/Registry/StaticAutoRegister.h"
#include "Core/String/StringBuilder.h"
#include "Core/String/StringUtil.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Base/Module/ModuleEntryAutoRegister.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class DevCommandRegistrySubsystem;
    class DevConsole;
    class SceneIterationKey;
    struct float3;
    struct ReflectedValue;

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
        /** @brief 아래 단계가 낸 실패를 그대로 올린다(`make( failure._reason )` 로 풀었다 다시 싸지 않는다). 인자가 잘못됐다는 뜻(빈 까닭)도 그대로 간다. */
        static unexpected<DevCommandFailure> make( const DevCommandFailure& failure ) { return unexpected<DevCommandFailure>( failure ); }
        /** @brief 일을 못 했다. 까닭은 @p error 의 글(`toString`)이다. 정의는 .cpp(서식 헤더를 이 헤더에 끌어오지 않는다). */
        SW_DEV_TOOLS_API static unexpected<DevCommandFailure> make( const Error& error );
        /** @brief 활성 씬이 없다. 씬을 읽는 명령이 모두 이 한 문구로 실패한다(어느 명령인지는 호출 쪽 답이 이미 안다). 이 헤더는 서브시스템 접근을 끌어오지 않으므로 찾는 쪽이 `engine::ActiveSceneUtil::findActiveObjectManager` 로 널을 본다. */
        static unexpected<DevCommandFailure> noActiveScene() { return make( "no active scene" ); }
        /** @brief `make` 의 서식판입니다(`%#`). 까닭 글을 짓는 StringBuilder 를 명령마다 적지 않는다(256 바이트, 넘치면 늘어 잘리지 않는다). */
        template <typename... Args>
        static unexpected<DevCommandFailure> makeFormat( string_view format, Args&&... args )
        {
            StringBuilder<constant::buffer::kMax256> text;
            text.appendFormat( format, std::forward<Args>( args )... );
            return make( text.view() );
        }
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

        /** @brief `ok` 의 서식판입니다(`%#`). 답 글을 짓는 StringBuilder 를 명령마다 적지 않는다(256 바이트, 넘치면 늘어 잘리지 않는다). */
        template <typename... Args>
        [[nodiscard]] static DevCommandReply okFormat( string_view format, Args&&... args )
        {
            StringBuilder<constant::buffer::kMax256> text;
            text.appendFormat( format, std::forward<Args>( args )... );
            return ok( text.toString() );
        }

        /** @brief 같은 글이 성공 답이거나 실패 까닭인 명령용입니다. @p bSucceeded 면 `ok`, 아니면 `DevCommandFailure::make` 와 같다(글을 로그에도 남기거나 반복으로 지어 서식 한 번으로 못 쓸 때). */
        [[nodiscard]] static expected<DevCommandReply, DevCommandFailure> okOrFailure( bool bSucceeded, string_view text )
        {
            if ( bSucceeded )
                return ok( string( text ) );
            return DevCommandFailure::make( text );
        }

        /** @brief `okOrFailure` 의 서식판입니다(`%#`). */
        template <typename... Args>
        [[nodiscard]] static expected<DevCommandReply, DevCommandFailure> okOrFailureFormat( bool bSucceeded, string_view format, Args&&... args )
        {
            StringBuilder<constant::buffer::kMax256> text;
            text.appendFormat( format, std::forward<Args>( args )... );
            return okOrFailure( bSucceeded, text.view() );
        }

        /** @brief 빈 성공 답입니다. 반복 · 조건으로 `append` · `appendFormat` 해 짓는 답의 시작이다(`StringBuilder` 를 따로 만들어 `toString()` 을 `ok` 에 넘기지 않는다). */
        [[nodiscard]] static DevCommandReply ok() { return DevCommandReply(); }

        /** @brief 답 글 뒤에 @p text 를 붙입니다. */
        DevCommandReply& append( string_view text )
        {
            _text += text;
            return *this;
        }

        /** @brief 답 글 뒤에 서식 글(`%#`)을 붙입니다. */
        template <typename... Args>
        DevCommandReply& appendFormat( string_view format, Args&&... args )
        {
            StringBuilder<>::appendFormatTo( _text, format, std::forward<Args>( args )... );
            return *this;
        }

        /** @brief 답 글입니다. 로그 `%#` 도 이것을 읽는다(`FormatString::HasDisplayText`). */
        [[nodiscard]] string_view toString() const { return _text; }

        /**
         * @brief 반사 메서드가 돌려준 값 @p returned 를 명령 결과로 바꿉니다(`exec` · 반사 명령 `FUNCTION( DevCommand )`).
         * @details `expected<void>` 의 오류와 bool 의 false 는 실패다. 나머지는 "@p label 값" 답이다. 정의는 .cpp(반사 헤더를 이 헤더에 끌어오지 않는다).
         */
        SW_DEV_TOOLS_API static expected<DevCommandReply, DevCommandFailure> fromReflectedReturn( string_view label, const ReflectedValue& returned );

    private:
        DevCommandReply() = default;

    private:
        string _text;
    };

    /** @brief 개발 명령 본문의 결과입니다. 성공은 `DevCommandReply::ok`, 실패는 `DevCommandFailure` 입니다. */
    using DevCommandResult = expected<DevCommandReply, DevCommandFailure>;

    /** @brief 개발 명령 하나의 본문입니다. @p listArgument 는 명령 이름 뒤의 단어입니다(따옴표로 묶은 것은 한 단어입니다). */
    using DevCommandFunction = DevCommandResult ( * )( const vector<string>& listArgument );
    /** @brief 씬 전체를 도는 개발 명령의 본문입니다. 레지스트리가 순회 열쇠를 넘긴다(틱 코드는 열쇠가 없다, `SceneIterationKey`). */
    using DevSceneCommandFunction = DevCommandResult ( * )( const SceneIterationKey& key, const vector<string>& listArgument );

    struct DevCommandRegistration;
    /** @brief 등록 줄 자신을 받는 명령 본문입니다. 실행 중에 지은 줄(반사 명령 `FUNCTION( DevCommand )`)이 쓴다 — 어느 함수를 부르는지는 줄의 `_pContext` 가 든다. */
    using DevBoundCommandFunction = DevCommandResult ( * )( const DevCommandRegistration& command, const vector<string>& listArgument );
    /** @brief 부른 콘솔을 읽는 명령 본문입니다(`help` · `set`). 그 콘솔의 전역 변수 표 · 명령 목록을 본다. */
    using DevConsoleCommandFunction = DevCommandResult ( * )( const DevConsole& console, const vector<string>& listArgument );

    /** @brief 드문 명령만 갖는 성질입니다. 등록 줄의 맨 뒤에 `DevCommandTrait::secretArguments<1u << 3>()` 처럼 적습니다. */
    struct DevCommandTrait
    {
        uint32 _secretArgumentMask{ 0 };     ///< `DevCommandRegistration::_secretArgumentMask`
        bool   _bRenderStableOrder{ false }; ///< `DevCommandRegistration::_bRenderStableOrder`

        /** @brief 비밀(비밀번호 · 토큰 · 티켓)을 받는 명령입니다. 비트 i 가 가릴 i 번째 인자다(명령 이름 뒤 1 부터). */
        template <uint32 kArgumentMask>
        [[nodiscard]] static constexpr DevCommandTrait secretArguments()
        {
            static_assert( kArgumentMask != 0, "비밀 명령은 가릴 인자를 하나 이상 밝힌다" );
            return DevCommandTrait{ kArgumentMask, false };
        }
        /** @brief 렌더의 시간 누적 기록(TAA · 노출)을 다시 세우는 명령입니다(`camera.cut`). */
        [[nodiscard]] static constexpr DevCommandTrait renderStable() { return DevCommandTrait{ 0, true }; }
    };

    /** @brief 개발 명령 하나의 등록 줄입니다. 문자열은 등록한 이미지(모듈)의 정적 저장소에 있습니다. 네 본문 중 하나만 있고, 부르는 길은 `DevCommandRegistrySubsystem::runTokens` 하나다. */
    struct DevCommandRegistration
    {
        /** @brief `SW_DEV_COMMAND` 가 두는 정적 등록자입니다. */
        using AutoRegister = ModuleEntryAutoRegister<DevCommandRegistrySubsystem, const DevCommandRegistration*>;

        /**
         * @class ArgumentCounts
         * @brief 사용법 글이 받는 인자 개수의 집합입니다. 등록 줄을 지을 때 사용법 글에서 한 번 구하고(`DevCommandRegistration`), `DevCommandRegistrySubsystem::run` 이 본문 앞에서 본다.
         * @details 사용법 글의 문법이다. 첫 낱말은 명령 이름이고 그 뒤가 인자다.
         *          - 낱말 하나가 인자 하나다. `<…>` 안의 공백은 낱말을 나누지 않는다(`<demo object>`).
         *          - `[ … ]` 묶음은 통째로 뺄 수 있고 겹칠 수 있다(`[build [trustFile]]`).
         *          - 홀로 선 `|` 는 갈래를 나눈다(`on | off | <pass> <draw>`). 맨 바깥 갈래는 명령 이름으로 다시 시작해도 된다. 낱말에 붙은 `|` 는 그 인자가 고르는 값이다(`<on|off>`).
         *          - 자동완성(`DevConsoleCompletion`)이 같은 글을 읽는다. `<a|b>` 는 그대로 치는 값이고, 값의 설명은 띄어 적는다(`<slot or bag slot>`).
         *          - `...` 로 끝나는 낱말(`<text...>` · `[note...]`)은 하나 이상을, 홀로 선 `...` 은 0 개 이상을 더 받는다.
         *          문법에 맞지 않는 글은 받는 개수가 없다(`isValid`). 등록 매크로는 컴파일을 멈추고 `subscribeEntry` 는 그 줄을 거절한다.
         *          최소 · 최대 둘이 아니라 집합인 까닭: `nav.moveto` 는 2 개나 4 개를 받고 3 개는 틀리다.
         *          낱말 값에 따라 달라지는 개수(`hud corner <자리>`)와 값의 꼴(숫자 · 범위 · 모르는 낱말)은 본문이 본다.
         *          언리얼 콘솔 명령(`FConsoleCommandWithArgsDelegate`)은 `TArray<FString>` 을 그대로 넘겨 본문마다 `Args.Num()` 을 본다. Godot 은 `Callable` 호출 입구가
         *          메서드 서명으로 개수를 한 번 본다(`CallError::CALL_ERROR_TOO_FEW_ARGUMENTS`). 여기는 Godot 쪽이고, 서명 자리에 이미 있던 사용법 글을 쓴다.
         */
        class ArgumentCounts
        {
        public:
            /**
             * @brief 명령 @p pName 의 사용법 글 @p pUsage 가 받는 개수를 구합니다. 글이 이름으로 시작하지 않거나 문법에 맞지 않으면 받는 개수가 없습니다.
             */
            [[nodiscard]] static constexpr ArgumentCounts parse( const utf8* pName, const utf8* pUsage )
            {
                if ( pName == nullptr || pUsage == nullptr )
                    return ArgumentCounts{ 0 };
                Cursor cursor{ pName, pUsage };
                if ( pName[0] == '\0' || skipName( cursor ) == false )
                    return ArgumentCounts{ 0 };
                const uint32 mask   = parseChoices( cursor, false );
                const bool   bWhole = cursor._bFailed == false && cursor.peek() == '\0'; // 남은 글자는 짝 없는 `]` 다
                return ArgumentCounts{ bWhole ? mask : 0 };
            }

            /** @brief 사용법 글이 문법에 맞았는가입니다. */
            [[nodiscard]] constexpr bool isValid() const { return _mask != 0; }
            /** @brief 인자 @p count 개를 받는가입니다. */
            [[nodiscard]] constexpr bool hasCount( size_t count ) const { return ( ( _mask >> ( count < kManyCount ? count : kManyCount ) ) & 1u ) != 0; }

        private:
            /// 이 개수부터는 한 칸으로 센다(가변 인자). 사용법 글이 낱말을 이만큼 적는 일은 없다.
            static constexpr size_t kManyCount      = 31;
            static constexpr size_t kEllipsisLength = 3;           ///< `...`
            static constexpr uint32 kNoArgument     = 1u << 0;     ///< 인자 0 개만
            static constexpr uint32 kOneArgument    = 1u << 1;     ///< 인자 1 개만
            static constexpr uint32 kAnyCount       = 0xFFFFFFFFu; ///< 0 개 이상 모두

            /** @brief 사용법 글을 읽는 자리입니다. */
            struct Cursor
            {
                const utf8* _pName{ nullptr };
                const utf8* _pText{ nullptr };
                size_t      _index{ 0 };
                bool        _bFailed{ false };

                constexpr utf8 peek() const { return _pText[_index]; }
            };

            explicit constexpr ArgumentCounts( uint32 mask )
                : _mask{ mask }
            {
            }

            /** @brief 낱말을 이어 적었을 때의 개수 집합입니다(두 집합의 원소끼리 더한 것). */
            static constexpr uint32 addCounts( uint32 left, uint32 right )
            {
                uint32 sum = 0;
                for ( size_t count = 0; count <= kManyCount; ++count )
                {
                    if ( ( ( left >> count ) & 1u ) == 0 )
                        continue;
                    sum |= ( right << count ) & ~( 1u << kManyCount );
                    if ( ( right >> ( kManyCount - count ) ) != 0 )
                        sum |= 1u << kManyCount;
                }
                return sum;
            }

            /** @brief 읽는 자리가 명령 이름(뒤가 공백이나 글 끝)이면 건너뛰고 true 입니다. */
            static constexpr bool skipName( Cursor& cursor )
            {
                size_t length = 0;
                while ( cursor._pName[length] != '\0' )
                {
                    if ( cursor._pText[cursor._index + length] != cursor._pName[length] )
                        return false;
                    ++length;
                }
                const utf8 next = cursor._pText[cursor._index + length];
                if ( next != ' ' && next != '\0' )
                    return false;
                cursor._index += length;
                return true;
            }

            static constexpr void skipSpaces( Cursor& cursor )
            {
                while ( cursor.peek() == ' ' )
                {
                    ++cursor._index;
                }
            }

            /** @brief 낱말 하나를 읽습니다. `<…>` 안의 공백 · 대괄호는 낱말의 일부다. */
            static constexpr uint32 parseWord( Cursor& cursor )
            {
                const size_t start      = cursor._index;
                int32        angleDepth = 0;
                while ( cursor.peek() != '\0' )
                {
                    const utf8 ch       = cursor.peek();
                    const bool bOutside = angleDepth == 0;
                    const bool bWordEnd = ch == ' ' || ch == ']';
                    if ( bOutside && bWordEnd )
                        break;
                    if ( bOutside && ch == '[' )
                        cursor._bFailed = true; // 낱말에 붙은 여는 대괄호(`a[b]`)
                    if ( ch == '<' )
                        ++angleDepth;
                    if ( ch == '>' )
                        --angleDepth;
                    if ( angleDepth < 0 )
                        cursor._bFailed = true; // 짝 없는 `>`
                    ++cursor._index;
                }
                const size_t length = cursor._index - start;
                const utf8*  pWord  = cursor._pText + start;
                if ( angleDepth != 0 || pWord[length - 1] == '|' )
                    cursor._bFailed = true;                                              // 닫지 않은 `<`, 낱말 끝에 붙은 `|`
                const size_t tail      = pWord[length - 1] == '>' ? length - 1 : length; // `<text...>` 는 닫는 꺾쇠 앞을 본다
                const bool   bEllipsis = tail >= kEllipsisLength && pWord[tail - 1] == '.' && pWord[tail - 2] == '.' && pWord[tail - 3] == '.';
                if ( bEllipsis == false )
                    return kOneArgument;
                return length == kEllipsisLength ? kAnyCount : kAnyCount & ~kNoArgument;
            }

            /** @brief `[ … ]` 묶음을 읽습니다. 통째로 뺄 수 있으니 0 개도 받는다. */
            static constexpr uint32 parseGroup( Cursor& cursor )
            {
                ++cursor._index;
                const uint32 inner = parseChoices( cursor, true );
                if ( cursor.peek() != ']' )
                {
                    cursor._bFailed = true;
                    return 0;
                }
                ++cursor._index;
                const utf8 next  = cursor.peek();
                const bool bEnds = next == '\0' || next == ' ' || next == ']';
                if ( bEnds == false )
                    cursor._bFailed = true; // 닫는 대괄호에 붙은 글자(`[a]b`)
                return inner | kNoArgument;
            }

            /** @brief 갈래 하나(낱말 · 대괄호 묶음의 줄)를 읽습니다. 홀로 선 `|` · 닫는 대괄호 · 글 끝에서 멈춘다. 낱말이 하나도 없으면 `kNoArgument` 다. */
            static constexpr uint32 parseSequence( Cursor& cursor )
            {
                uint32 mask = kNoArgument;
                while ( cursor._bFailed == false )
                {
                    skipSpaces( cursor );
                    const utf8 ch = cursor.peek();
                    if ( ch == '\0' || ch == ']' )
                        break;
                    if ( ch == '|' )
                    {
                        const utf8 next = cursor._pText[cursor._index + 1];
                        if ( next != ' ' && next != '\0' )
                            cursor._bFailed = true; // 낱말 앞에 붙은 `|`
                        break;
                    }
                    mask = addCounts( mask, ch == '[' ? parseGroup( cursor ) : parseWord( cursor ) );
                }
                return mask;
            }

            /** @brief 홀로 선 `|` 로 나뉜 갈래를 읽어 합칩니다. @p bInGroup 이 false 면 맨 바깥이라 둘째 갈래부터 명령 이름으로 다시 시작해도 된다. */
            static constexpr uint32 parseChoices( Cursor& cursor, bool bInGroup )
            {
                uint32 mask   = 0;
                bool   bFirst = true;
                while ( cursor._bFailed == false )
                {
                    skipSpaces( cursor );
                    const bool   bMayRepeatName = bInGroup == false && bFirst == false;
                    const bool   bNamed         = bMayRepeatName && skipName( cursor );
                    const uint32 sequence       = parseSequence( cursor );
                    // 빈 갈래는 맨 바깥의 "인자 없음" 뿐이다(첫 갈래이거나 명령 이름만 적은 갈래).
                    const bool bMayBeEmpty = bInGroup == false && ( bFirst || bNamed );
                    if ( sequence == kNoArgument && bMayBeEmpty == false )
                        cursor._bFailed = true;
                    mask |= sequence;
                    bFirst = false;
                    if ( cursor.peek() != '|' )
                        break;
                    ++cursor._index;
                }
                return mask;
            }

        private:
            uint32 _mask; ///< 비트 n 이 서면 인자 n 개를 받는다(비트 `kManyCount` 는 그 이상 모두). 0 이면 사용법 글이 문법에 맞지 않는다.
        };

        const utf8*               _pName;        ///< 콘솔에 치는 이름입니다(점으로 묶습니다. 예: `debugdraw.category`). 대소문자를 가리지 않습니다.
        const utf8*               _pUsage;       ///< 사용법 한 줄(`teleport <object> <x> <y> <z>`). 문법은 `ArgumentCounts` 다.
        const utf8*               _pHelp;        ///< 설명 한 줄입니다.
        DevCommandFunction        _pFunc;        ///< 보통 명령
        DevSceneCommandFunction   _pSceneFunc;   ///< 씬 전체를 도는 명령
        DevBoundCommandFunction   _pBoundFunc;   ///< 줄 자신을 받는 명령(실행 중에 지은 줄)
        DevConsoleCommandFunction _pConsoleFunc; ///< 부른 콘솔을 읽는 명령
        const void*               _pContext;     ///< `_pBoundFunc` 가 읽는 문맥(지은 쪽이 소유한다)
        /**
         * @brief 로그 · 입력 기록에서 가릴 인자 자리입니다. 비트 i 가 i 번째 인자(명령 이름 뒤 1 부터)다(`DevCommandTrait::secretArguments`).
         * @details 사용법의 자리 이름으로 짐작하면 `<token>` · `<ticket>` 처럼 적은 비밀이 그대로 남는다. 등록한 쪽이 자리를 밝힌다.
         */
        uint32 _secretArgumentMask;
        /// 사용법 글이 받는 인자 개수입니다. 생성자가 `_pUsage` 에서 구한다 — 개수를 따로 적는 칸을 두면 사용법 글과 어긋난다.
        ArgumentCounts _argumentCounts;
        /// 렌더의 시간 누적 기록(TAA · 노출)을 다시 세우는 명령이다(`DevCommandTrait::renderStable`, 예 `camera.cut`). 시나리오 시작 검사가 사진 앞 정착 차례에 센다
        uint8 _bRenderStableOrder : 1;

        constexpr DevCommandRegistration( const utf8* pName, const utf8* pUsage, const utf8* pHelp, DevCommandFunction pFunc, DevCommandTrait trait = {} )
            : DevCommandRegistration{ pName, pUsage, pHelp, pFunc, nullptr, nullptr, nullptr, nullptr, trait }
        {
        }
        /** @brief 씬 전체를 도는 명령입니다. */
        constexpr DevCommandRegistration( const utf8* pName, const utf8* pUsage, const utf8* pHelp, DevSceneCommandFunction pSceneFunc, DevCommandTrait trait = {} )
            : DevCommandRegistration{ pName, pUsage, pHelp, nullptr, pSceneFunc, nullptr, nullptr, nullptr, trait }
        {
        }
        /** @brief 실행 중에 지은 줄입니다. 본문이 줄 자신을 받아 @p pContext 를 읽는다. */
        constexpr DevCommandRegistration( const utf8* pName, const utf8* pUsage, const utf8* pHelp, DevBoundCommandFunction pBoundFunc, const void* pContext )
            : DevCommandRegistration{ pName, pUsage, pHelp, nullptr, nullptr, pBoundFunc, nullptr, pContext, DevCommandTrait{} }
        {
        }
        /** @brief 부른 콘솔을 읽는 명령입니다. */
        constexpr DevCommandRegistration( const utf8* pName, const utf8* pUsage, const utf8* pHelp, DevConsoleCommandFunction pConsoleFunc, DevCommandTrait trait = {} )
            : DevCommandRegistration{ pName, pUsage, pHelp, nullptr, nullptr, nullptr, pConsoleFunc, nullptr, trait }
        {
        }

    private:
        constexpr DevCommandRegistration( const utf8* pName, const utf8* pUsage, const utf8* pHelp, DevCommandFunction pFunc, DevSceneCommandFunction pSceneFunc, DevBoundCommandFunction pBoundFunc,
                                          DevConsoleCommandFunction pConsoleFunc, const void* pContext, DevCommandTrait trait )
            : _pName{ pName }
            , _pUsage{ pUsage }
            , _pHelp{ pHelp }
            , _pFunc{ pFunc }
            , _pSceneFunc{ pSceneFunc }
            , _pBoundFunc{ pBoundFunc }
            , _pConsoleFunc{ pConsoleFunc }
            , _pContext{ pContext }
            , _secretArgumentMask{ trait._secretArgumentMask }
            , _argumentCounts{ ArgumentCounts::parse( pName, pUsage ) }
            , _bRenderStableOrder{ trait._bRenderStableOrder ? SW_TRUE : SW_FALSE }
        {
        }
    };

    /**
     * @class DevCommandRegistrySubsystem
     * @brief 개발 명령의 레지스트리입니다(엔진 서비스 범위가 소유한다). 엔진 · 게임 · 키트 · 에디터 모듈이 등록하고 모듈을 내리기 전에 뺀다.
     * @details 명령은 자기 .cpp 에 `SW_DEV_COMMAND` 한 줄로 등록한다. 등록자는 링크 때 목록에만 달리고 모듈을 올리는 길이 붙인다(`DevCommandRegistration::AutoRegister`) — 정적 초기화 때는 서비스가 아직 없다.
     *          같은 이름의 둘째 등록은 경고와 함께 거절한다.
     *          등록 · 해제는 이미지 로더 스레드(정적 초기화)에서, 조회는 콘솔(게임 스레드)에서 오므로 등록 목록은 잠금 하나로 지킨다.
     *          명령 본문은 잠금 밖에서 부른다(찾은 등록 줄은 그 모듈이 내려가기 전까지 산다). 프레임마다 도는 경로가 아니다.
     */
    REFLECT( DevReflect )
    class SW_DEV_TOOLS_API DevCommandRegistrySubsystem final : public Subsystem
    {
    public:
        REFLECT_BODY( DevReflect );
        SW_SUBSYSTEM_NAME( "DevCommandRegistrySubsystem", MemoryTag::EngineMisc );

        DevCommandRegistrySubsystem();

        /**
         * @brief 쓸 자리 · 읽을 디스크 파일 인자를 읽습니다 - 절대 경로(시나리오의 `{out}/…`)만 받는다. 작업 폴더 상대 경로는 받지 않는다(R5 - 작업 폴더를 바꾸면 다른 곳을 썼다).
         * @return 절대 경로면 구분자를 `/` 로 맞춘 경로, 아니면 까닭을 담은 실패입니다. 명령이 모두 같은 입구로 읽는다.
         */
        [[nodiscard]] static expected<AbsolutePath, DevCommandFailure> readDiskPathArgument( string_view argument );
        /**
         * @brief 에셋 인자를 읽습니다 — `guid:<32자>` 참조는 색인으로 지금 에셋 id 를 풀고 경로 글은 그대로 냅니다(`AssetIndex::readReferenceText`).
         * @details 명령마다 인자를 경로 글 그대로 쓰면 시나리오 · 콘솔이 정체성을 적지 못해 에셋을 옮길 때 낡는다. 에셋을 받는 명령은 이 입구로 읽는다.
         * @return GUID 글이 틀렸거나 색인에 없으면 까닭을 담은 실패입니다(다른 에셋으로 대신하지 않는다).
         */
        [[nodiscard]] static expected<string, DevCommandFailure> readAssetArgument( string_view argument );
        /** @brief 개수 인자(프레임 수 · 초)를 읽습니다. 숫자만으로 된 1000000 이하의 값이면 true 입니다(부호 · 공백 · 소수는 받지 않는다). */
        [[nodiscard]] static bool readCountArgument( string_view argument, uint32& outValue );
        /**
         * @brief 정수 인자(초 · 번호 · 인원)를 [@p minValue, @p maxValue] 안에서 읽습니다. 명령마다 `parseInt` 뒤 범위를 손으로 비교하지 않고 이 입구로 읽는다.
         * @return 정수가 아니거나 범위 밖이면 false 이고(사용법으로 거절) @p outValue 는 그대로입니다. 위 끝이 없으면 `MathUtil::kMaxInt32` 를 넘긴다.
         *         끝을 빼는 색인 범위 [0, 개수) 는 @p maxValue 에 개수 − 1 을 넘긴다(개수가 0 이면 모두 거절된다).
         */
        [[nodiscard]] static bool readIntArgument( string_view argument, int32 minValue, int32 maxValue, int32& outValue );
        /** @brief 64 비트 정수 인자(재화 양)를 [@p minValue, @p maxValue] 안에서 읽습니다. 나머지는 `readIntArgument` 와 같다. */
        [[nodiscard]] static bool readInt64Argument( string_view argument, int64 minValue, int64 maxValue, int64& outValue );
        /** @brief 실수 인자를 [@p minValue, @p maxValue] 안에서 읽습니다. NaN 은 범위 밖이다. 나머지는 `readIntArgument` 와 같다(위 끝이 없으면 `MathUtil::kMaxFloat`). */
        [[nodiscard]] static bool readFloatArgument( string_view argument, float32 minValue, float32 maxValue, float32& outValue );
        /** @brief 0 보다 큰 실수 인자(초 · 간격)를 읽습니다. 아래 끝 0 을 빼는 범위라 `readFloatArgument` 로는 적을 수 없다. 0 · 음수 · NaN 은 거절한다. */
        [[nodiscard]] static bool readPositiveFloatArgument( string_view argument, float32& outValue );
        /** @brief @p first 부터 낱말 셋을 x · y · z 실수로 읽습니다(위치 · 속도). 셋이 모자라거나 하나라도 유한한 실수가 아니면 false 이고 @p outValue 는 그대로입니다. */
        [[nodiscard]] static bool readFloat3Argument( const vector<string>& listArgument, size_t first, float3& outValue );
        /**
         * @brief 개발 명령의 선택 불리언 인자(`hud on`, `cheat.god off` 등)를 읽습니다. 철자 표는 `StringUtil::tryParseBool` 하나입니다.
         * @details 명령마다 `== "on"` 을 손으로 비교하면 철자(`1`, `true`, 대소문자)가 명령마다 갈라졌다. 인자 읽기는 이 함수로만 한다.
         * @param index    읽을 인자의 자리입니다.
         * @param outbValue 인자가 없으면 건드리지 않으므로(호출자의 뒤집기 기본값이 남는다) 미리 기본값을 넣어 두세요. 읽지 못하면 그대로 둡니다.
         * @return 인자가 없거나(기본값을 쓴다) 불리언으로 읽었으면 true, 있는데 읽지 못하면 false(사용법으로 거절)입니다.
         */
        [[nodiscard]] static bool readOptionalBoolArgument( const vector<string>& listArgument, size_t index, bool& outbValue )
        {
            return index >= listArgument.size() || StringUtil::tryParseBool( listArgument[index], outbValue );
        }

        /**
         * @brief 명령을 올리고 그 등록을 소유하는 구독을 돌려줍니다. 구독이 풀리면 명령이 빠진다(정적 등록자와 실행 중에 지은 줄이 같은 길로 올린다).
         * @details 이름이 비었거나 이미 있거나 사용법 글이 문법(`DevCommandRegistration::ArgumentCounts`)에 맞지 않으면 빈 구독입니다. 해제는 목록이 잠금을 잡고 한다.
         */
        [[nodiscard]] Subscription subscribeEntry( const DevCommandRegistration* pRegistration );
        /** @brief 이름(대소문자 무시)으로 명령을 찾습니다. */
        const DevCommandRegistration* findCommand( string_view name ) const;
        /**
         * @brief 나눈 줄 @p listToken(0 번은 명령 이름, `StringUtil::splitQuotedTokens`)의 인자로 @p command 를 부르고, 인자 사본을 지웁니다.
         * @details 인자에는 비밀(`net.ticketconnect` 의 비밀번호)이 들 수 있다. 콘솔과 시나리오 `<DevCommand>` 가 이 길로 불러 사본을 빠뜨리지 않는다. @p listToken 은 부른 쪽이 지운다.
         *          @p pConsole 은 콘솔을 읽는 명령에 넘긴다. 콘솔 밖에서 부르면(nullptr) 엔진 전역 변수 표를 보는 콘솔이다.
         */
        [[nodiscard]] static DevCommandResult runTokens( const DevCommandRegistration& command, const vector<string>& listToken, const DevConsole* pConsole = nullptr );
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
        /**
         * @brief @p command 의 본문을 부릅니다(씬을 도는 명령이면 순회 열쇠를 넘긴다). 본문의 결과 그대로입니다.
         * @details 인자 개수가 사용법 글과 다르면(`DevCommandRegistration::_argumentCounts`) 본문을 부르지 않고 `DevCommandFailure::invalidArguments` 로 거절한다.
         *          본문은 사용법 글이 받는 개수 안에서 `listArgument[n]` 을 바로 읽는다 — 개수를 다시 보지 않는다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        static DevCommandResult run( const DevCommandRegistration& command, const vector<string>& listArgument );

    private:
        LockedRegistrationList<const DevCommandRegistration> _registration; ///< 이름은 대소문자를 무시하고, 이름 없는 등록은 거절한다(명령 실행은 잠금 밖)

        SW_SUBSYSTEM_SLOT( DevCommandRegistrySubsystem, Required, GameVisible );
    };
} // namespace sw

// 개발 명령을 등록하지 못하는 번역 단위(에디터 MVVM View — 명령은 모델을 바꾼다)는 빌드가 SW_DEV_COMMAND_REGISTRATION=0 을 준다. 엔진은 그 까닭을 모른다.
#ifndef SW_DEV_COMMAND_REGISTRATION
    #define SW_DEV_COMMAND_REGISTRATION 1
#endif

/**
 * @brief 개발 명령을 개발 전용 소스(DevFolders.json 의 `Dev/` · DevTools · GameFrameworkDev)에서 등록합니다(언리얼 `FAutoConsoleCommand` 처럼 기능 곁의 개발 폴더에 둔다).
 *        배포 구성에는 이 헤더가 없다 — 배포가 짓는 TU 에 개발 명령 본문을 둘 수 없다. 파일 이름으로 배포에서 빼지 않는다(`docs/agents/CppStyle.md "Build configuration switches"`).
 * @param varName 파일 안에서 유일한 이름 조각(변수 이름용)
 * @param pName   콘솔에 치는 이름(리터럴)
 * @param pUsage  사용법 한 줄
 * @param pHelp   설명 한 줄
 * @param ...     본문 `DevCommandResult( const vector<string>& )` 입니다. 씬 전체를 도는 명령(`scene.tree`)은 `const SceneIterationKey&` 를, 콘솔을 읽는 명령(`set`)은 `const DevConsole&` 를 앞에 더 받는다. 비밀 인자 · 렌더 정착처럼 드문 성질은 그 뒤에 `DevCommandTrait` 로 적는다.
 */
#define SW_DEV_COMMAND( varName, pName, pUsage, pHelp, ... )                                                                                          \
    SW_DEV_REGISTRATION_PATH_CHECK( "SW_DEV_COMMAND" );                                                                                               \
    static_assert( SW_DEV_COMMAND_REGISTRATION, "dev command " pName ": an MVVM View may not register dev commands - put it in the panel's Model/" ); \
    static_assert( ::sw::DevCommandRegistration::ArgumentCounts::parse( pName, pUsage ).isValid(),                                                    \
                   "개발 명령 " pName ": 사용법 글이 문법에 맞지 않는다(DevCommandArgumentCounts) - " pUsage );                                       \
    SW_STATIC_REGISTRATION( DevCommandRegistration, varName, pName, pUsage, pHelp, __VA_ARGS__ )
