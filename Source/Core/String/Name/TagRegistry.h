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
#include "Core/Container/vector.h"
#include "Core/String/Name/TagID.h"
#include "Core/String/Name/hashed_string.h"

namespace sw
{
    /**
     * @class TagRegistry
     * @brief 프로세스 하나의 태그 표입니다(전부 static, 어느 스레드에서 불러도 된다). 이름은 대소문자를 무시한다.
     * @details 몸통은 `DeclaredNameRegistry<TagID, hashed_string::computeHash( "Tag" )>` 이고 줄은 이름 풀이 든다(`HashedStringPool::findDeclaredNameTable`). 글자와 수명이 같아 엔진을 다시 세우면 빈 표에서 다시 선언된다.
     */
    class SW_API TagRegistry
    {
    public:
        /**
         * @brief @p parent 아래에 @p leafName 태그를 선언합니다. @p parent 가 빈 태그면 뿌리 태그입니다. 전체 이름은 `부모 이름.leafName` 입니다.
         * @return 선언한 태그와 새로 더했는지입니다(같은 철자로 이미 있으면 그 태그이고 `_bAdded` 는 false — 여러 팩의 표가 공용 뿌리를 함께 선언한다). @p leafName 이 비었거나 '.' 를 담았거나
         *         @p parent 가 선언되지 않았으면 `InvalidArgument`, 같은 태그가 다른 철자(대소문자)로 이미 있거나 다른 이름과 해시가 부딪히면 `AlreadyExists` 이고 표는 그대로입니다.
         */
        [[nodiscard]] static expected<DeclaredNameResult<TagID>> declare( TagID parent, string_view leafName );
        /** @brief 선언된 태그 @p name(전체 이름)입니다. 없으면 비었습니다. 사람이 친 글(에디터 칸 · 개발 명령)처럼 없을 수 있는 이름을 묻습니다. */
        [[nodiscard]] static optional<TagID> find( string_view name );
        /**
         * @brief 데이터가 적은 태그 이름 @p name 을 풉니다. 선언되지 않았으면 오류 로그(`TagRegistry.Undeclared`, @p sourceName 과 이름)를 남기고 `NotFound` 입니다.
         * @details 읽는 쪽은 실패를 로드 실패로 올린다. 빈 태그로 바꿔 읽기를 잇지 않는다 — 오타가 "태그 없음" 으로 조용히 읽히는 길이 그것이다.
         */
        [[nodiscard]] static expected<TagID> resolve( string_view name, string_view sourceName );
        /**
         * @brief 코드가 아는 태그 @p name 입니다(`State.Dead`). 선언되지 않았으면 멈춘다 — 코드와 태그 표가 어긋난 것이고 대신 쓸 태그가 없다.
         * @details 값을 함수 정적으로 쥐지 않는다(엔진을 다시 세우면 표가 새로 선다). 풀이 표와 같은 수명으로 풀어 둔 값을 쥐므로(`DeclaredNameRegistry::findNative`) 틱 · 후보마다 불러도 표 잠금을 잡지 않는다.
         *          이름은 리터럴 상수 하나다(`HashedNameLiteral`) — 글 변수를 넘기지 못하게 해 부를 때마다 이름을 해시하는 길이 없다.
         */
        [[nodiscard]] static TagID requireNative( const HashedNameLiteral& name );
        /**
         * @brief @p listTag 가운데 @p parent 이거나 그 하위 태그(`TagID::isSubtagOf`)가 있으면 true 입니다. @p parent 가 빈 태그면 false 입니다.
         * @details 표 잠금을 한 번만 잡는다. 태그 집합의 계층 판정(`TagContainer::hasTag`)은 태그마다 `isSubtagOf` 를 부르지 않고 이것을 쓴다.
         */
        [[nodiscard]] static bool containsSelfOrDescendant( const vector<TagID>& listTag, TagID parent );
        /** @brief @p tag 의 부모입니다. 뿌리 태그 · 빈 태그 · 선언되지 않은 태그면 빈 태그입니다. */
        [[nodiscard]] static TagID getParent( TagID tag );
        /** @brief 선언된 태그를 전체 이름순(대소문자 무시)으로 @p outListTag 에 채웁니다(먼저 비운다). 에디터의 태그 선택기가 읽는다. */
        static void collectAll( vector<TagID>& outListTag );
        /**
         * @brief @p tag 의 선언을 뺍니다. 모드를 내릴 때 그 모드가 더한 태그를 선언의 역순으로 뺀다(`DeclarationCatalogSubsystem::removeNames`).
         * @return 선언되지 않았으면 `NotFound`, 아직 자식이 선언돼 있으면 `InvalidArgument` 이고 표는 그대로입니다.
         */
        [[nodiscard]] static expected<void> remove( TagID tag );

    private:
        friend struct TagRegistryTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 선언된 태그 수입니다. */
        [[nodiscard]] static size_t getCount();
    };
} // namespace sw
