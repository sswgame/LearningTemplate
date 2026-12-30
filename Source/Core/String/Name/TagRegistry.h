/**
 * @file TagRegistry.h
 * @brief 태그의 정본 등록 표입니다. 태그는 여기 선언된 것만 있고, 이름 → `TagID` 는 이 표의 조회 하나로만 만든다.
 * @details 선언은 데이터가 한다 — 마운트된 팩마다 `*.tags.xml` 이 제 콘텐츠와 코드가 쓰는 태그를 적고, `DeclarationCatalogSubsystem` 이 기동 때 모아 읽는다. 표는 나무다 — 태그마다 부모 링크를 들고,
 *          `TagID::isSubtagOf` 는 그 링크를 따라 올라간다. 이름 글자의 접두로 부모를 가리지 않는다. 언리얼 `UGameplayTagsManager` 와 같은 자리이고,
 *          팩마다 제 표를 두는 것은 언리얼 플러그인의 `Config/Tags/<이름>.ini` 와 같다.
 *          빼기(`remove`)는 모드처럼 세션 중에 붙었다 떨어지는 팩만 쓴다. 뺀 뒤에도 이미 든 값의 글자는 이름 풀에 남아 읽을 수 있고, 그 이름을 새로 읽는 데이터는 로드 오류다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/String/Name/DeclaredNameRegistry.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/Name/hashed_string.h"

namespace sw
{
    /**
     * @class TagRegistry
     * @brief 프로세스 하나의 태그 표입니다. 찾기 · 풀기 · 계층 판정 · 빼기는 선언 표(`DeclaredNameRegistry`)의 것이고, 태그만의 규칙(부모 아래 한 칸씩 선언 · 코드가 아는 태그)을 더한다.
     */
    class SW_API TagRegistry : public DeclaredNameRegistry<TagID>
    {
    public:
        /**
         * @brief @p parent 아래에 @p leafName 태그를 선언합니다. @p parent 가 빈 태그면 뿌리 태그입니다. 전체 이름은 `부모 이름.leafName` 입니다.
         * @return 선언한 태그와 새로 더했는지입니다(같은 철자로 이미 있으면 그 태그이고 `_bAdded` 는 false — 여러 팩의 표가 공용 뿌리를 함께 선언한다). @p leafName 이 비었거나 '.' 를 담았거나
         *         @p parent 가 선언되지 않았으면 `InvalidArgument`, 같은 태그가 다른 철자(대소문자)로 이미 있거나 다른 이름과 해시가 부딪히면 `AlreadyExists` 이고 표는 그대로입니다.
         */
        [[nodiscard]] static expected<TagID::DeclareResult> declare( TagID parent, string_view leafName );
        /**
         * @brief 코드가 아는 태그 @p name 입니다(`State.Dead`). 선언되지 않았으면 멈춘다 — 코드와 태그 표가 어긋난 것이고 대신 쓸 태그가 없다.
         * @details 값을 함수 정적으로 쥐지 않는다(엔진을 다시 세우면 표가 새로 선다). 풀이 표와 같은 수명으로 풀어 둔 값을 쥐므로(`DeclaredNameRegistry::findNative`) 틱 · 후보마다 불러도 표 잠금을 잡지 않는다.
         *          이름은 리터럴 상수 하나다(`HashedNameLiteral`) — 글 변수를 넘기지 못하게 해 부를 때마다 이름을 해시하는 길이 없다.
         */
        [[nodiscard]] static TagID requireNative( const HashedNameLiteral& name );
    };
} // namespace sw
