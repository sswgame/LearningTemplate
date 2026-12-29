/**
 * @file SceneTreeRow.h
 * @brief 개발 명령 `scene.tree` 답의 오브젝트 한 줄입니다. 쓰는 쪽(서버의 명령)과 읽는 쪽(에디터 원격 검사기)이 이 형식 하나를 지난다.
 * @details 답은 머리 줄 `objects <수>`, 오브젝트마다 한 줄, 한도에 닿았으면 끝 줄 `... (limit reached)` 이다.
 *          오브젝트 줄은 칸을 탭으로 가른다(`<id>\t<이름>\t<부모 이름>\t<0|1>\t<컴포넌트,…>`). 글 칸은 역슬래시 · 탭 · 줄바꿈을 `\\` · `\t` · `\n` · `\r` 로 적어
 *          이름에 어떤 글자가 들어도 칸이 갈리지 않는다. 빈 이름은 이름 없는 오브젝트, 빈 부모 이름은 부모가 없거나 부모에 이름이 없다는 뜻이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @struct SceneTreeRow @brief `scene.tree` 답의 오브젝트 한 줄입니다. */
    REFLECT( DevReflect )
    struct SW_DEV_ENGINE_API SceneTreeRow
    {
        REFLECT_BODY( DevReflect );
        string _name{};        ///< 이름(비면 이름 없는 오브젝트 — `object.dump` 로 읽을 수 없다)
        string _parentName{};  ///< 부모 이름(비면 부모가 없거나 부모에 이름이 없다)
        string _components{};  ///< 쉼표로 이은 컴포넌트 형식 이름
        uint64 _objectID{ 0 }; ///< 서버 프로세스 안의 오브젝트 ID
        bool   _bActive{ false };

        /** @brief 답의 머리 줄(`objects <수>`)을 붙입니다. */
        static void appendHead( string& inoutText, size_t objectCount );
        /** @brief 한도에 닿았다는 끝 줄을 붙입니다. */
        static void appendLimitReached( string& inoutText );
        /** @brief 이 줄을 붙입니다(끝에 줄바꿈). */
        void appendLine( string& inoutText ) const;
        /** @brief 답 전체를 읽습니다. 머리 줄 · 끝 줄 · 빈 줄은 건너뛰고, 형식이 틀린 오브젝트 줄이 하나라도 있으면 없음입니다. */
        [[nodiscard]] static optional<vector<SceneTreeRow>> tryParseReply( string_view replyText );

    private:
        /** @brief 오브젝트 줄 하나를 읽습니다. 형식이 틀리면 없음입니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static optional<SceneTreeRow> tryParseLine( string_view line );
    };
} // namespace sw
