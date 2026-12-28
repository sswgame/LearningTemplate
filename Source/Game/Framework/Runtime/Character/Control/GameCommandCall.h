/**
 * @file GameCommandCall.h
 * @brief 명령 함수 호출 하나(함수 이름 + 인자)를 명령 트랙 바이트로 적고, 그 바이트로 받는 쪽의 반사 함수를 다시 부릅니다.
 * @details 게임 상태 명령 하나는 받는 컴포넌트의 반사 함수 하나다(`FUNCTION`). 종류 번호 · `switch` 가 없어 명령을 더할 때 고치는 곳은 그 함수 하나이고,
 *          이름을 실으므로 명령을 끼워 넣어도 옛 기록이 다른 명령을 돌지 않는다(언리얼 데모 녹화가 RPC 를 함수 이름으로 싣는 자리).
 *          - 명령 함수의 꼴: `FUNCTION( Command )` 를 적고, 받는 쪽이 정한 결과 형식 하나를 돌려주며(`optional<결과>` 도 같다), 인자는 `int32` · `float32` · 글(`string_view` · `string` · `hashed_string`)이다.
 *            표지가 없는 반사 함수는 결과 형식 · 인자가 같아도 기록의 이름으로 부르지 못한다 — 리플레이 파일은 바깥 입력이고, 허용 목록은 꼴이 아니라 표지다.
 *          - 명령 함수는 두 번 들어온다. 처음에는 제 이름과 인자를 적어 명령 입구(`ControlSystem::acceptCommand`)에 넣고, 입구를 지난 뒤(라이브 · 재생)
 *            `invoke` 가 같은 함수를 다시 부를 때 규칙을 적용한다. 라이브도 적은 바이트를 되읽어 부르므로 기록과 재생이 같은 길이다.
 *            제 이름은 `SW_CURRENT_FUNCTION_NAME` 로 넘긴다 — 글로 다시 적으면 함수 이름을 바꿔도 컴파일되고 그 명령이 늘 빈 답이 된다.
 *          - 클라이언트가 원격으로 부를 수 있는 명령은 `FUNCTION( Server, Reliable, Validate )` 를 더 적는다(`RemoteCallServer` — 그때 글 인자는 `string_view` · `string` 이다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/ReflectedValue.h"

namespace sw
{
    class BitReader;
    class BitWriter;

    struct TypeInfo;

    /** @brief 명령 함수 호출의 바이트 꼴과 되부르기입니다. */
    struct SW_GAME_API GameCommandCall
    {
        /** @brief 함수 이름 · 글 인자 하나의 바이트 상한입니다. 읽기가 이보다 긴 글을 거절하므로 쓰기도 쓰지 않는다. */
        static constexpr int32 kMaxNameBytes = 64;

        /**
         * @brief 함수 @p function 을 @p args 로 부르는 호출을 적습니다. 인자는 그 함수의 선언 차례 그대로 넘깁니다(`int32` · `float32` · `string_view` — 이름은 `view()` 로 넘긴다).
         * @return 글이 `kMaxNameBytes` 를 넘으면 오류를 남기고 false 입니다. 부르는 쪽은 명령을 내지 않는다(재생이 그 바이트를 읽지 못해 갈린다).
         */
        template <typename... TArgs>
        [[nodiscard]] static bool write( BitWriter& writer, string_view function, const TArgs&... args )
        {
            bool bWritten = writeText( writer, function );
            ( ( bWritten = bWritten && writeArgument( writer, args ) ), ... );
            return bWritten;
        }

        /**
         * @brief `write` 의 바이트를 읽어 @p type 의 명령 함수를 @p pInstance 에 부릅니다. `FUNCTION( Command )` 이고 결과 형식이 @p TResult 인 함수만 명령 함수입니다.
         * @return 바이트가 깨졌거나, 그 이름의 명령 함수가 없거나, 인자가 맞지 않으면 오류를 남기고 비어 있습니다(함수를 부르지 않는다). 함수가 빈 값을 돌려줘도 비어 있습니다.
         */
        template <typename TResult>
        [[nodiscard]] static optional<TResult> invoke( BitReader& reader, const TypeInfo& type, void* pInstance )
        {
            ReflectedValue result;
            if ( invokeFunction( reader, type, pInstance, ReflectBuiltinInfo::getReflectTypeName<TResult>(), result ) == false )
                return nullopt;
            const TResult* const pResult = result.findValue<TResult>();
            if ( pResult == nullptr )
                return nullopt;
            return *pResult;
        }

    private:
        [[nodiscard]] static bool writeText( BitWriter& writer, string_view text );
        [[nodiscard]] static bool writeArgument( BitWriter& writer, int32 number );
        [[nodiscard]] static bool writeArgument( BitWriter& writer, float32 number );
        [[nodiscard]] static bool writeArgument( BitWriter& writer, string_view text ) { return writeText( writer, text ); }
        [[nodiscard]] static bool writeArgument( BitWriter& writer, const hashed_string& text ) { return writeText( writer, text.view() ); }
        /** @brief `invoke` 의 몸통입니다. 결과 형식의 정규 이름이 @p resultTypeName 인 명령 함수만 부릅니다. */
        [[nodiscard]] static bool invokeFunction( BitReader& reader, const TypeInfo& type, void* pInstance, const hashed_string& resultTypeName, ReflectedValue& outResult );
    };
} // namespace sw
