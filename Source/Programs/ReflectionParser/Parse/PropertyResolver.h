/**
 * @file PropertyResolver.h
 * @brief 프로퍼티 · 함수 인자의 형식(사용자 별칭 · 컨테이너 트리 · 컴포넌트 핸들 · 에셋 참조)과 애노테이션이 이름으로 적은 상수를 값으로 풉니다.
 * @details 모양이 틀리면 오류를 남기고 false 입니다 — 조용히 빼면 그 칸은 저장 · 범위 검사 없이 넘어갑니다.
 *          컨테이너는 ReflectBuiltins 의 표기 규칙(`ContainerTypeMap`)으로 압니다.
 */
#pragma once
#include "Core/CoreMinimal.h"

#include <clang-c/Index.h>

namespace sw
{
    class PCHDeclarations;
    struct ParsedFunctionInfo;
    struct ParsedPropertyInfo;
    struct ParserSession;

    /** @brief 프로퍼티 · 함수 인자의 형식(사용자 별칭 · 컨테이너 트리 · 컴포넌트 핸들 · 에셋 참조)과 애노테이션이 이름으로 적은 상수를 값으로 풉니다. */
    struct PropertyResolver
    {
        /**
         * @brief 타입을 사용자 별칭을 벗긴 표기로 바꿉니다. 템플릿 인자 안의 별칭도 끝까지 벗깁니다(`vector<AccountID>` 는 `vector<uint64>`).
         * @details 원소 이름만 벗기고 컨테이너 이름을 적힌 대로 두면 프로퍼티의 기록 타입 이름(`vector<AccountID>`)이 별칭을 쓰지 않던 빌드(`vector<uint64>`)와 달라
         *          그 빌드가 쓴 레코드를 읽지 못합니다. 그래서 프로퍼티 이름, 원소 이름, 키 이름이 모두 이 함수를 거칩니다.
         *          인자 중 하나라도 타입이 아니면(`std::array<int32, 4>` 의 4) 인자를 다시 짜지 않습니다.
         * @return 별칭을 하나라도 벗겼으면 true 입니다. 거짓이면 @p outSpelling 은 clang 의 표기 그대로입니다.
         */
        [[nodiscard]] static bool tryResolveAliasSpelling( CXType type, const ParserSession& session, string& outSpelling );

        /**
         * @brief 프로퍼티 타입이 사용자 별칭(`using` · `typedef`)이면 알려진 이름이 나올 때까지 벗겨 그 타입을 돌려줍니다.
         * @details 적힌 이름만 보면 `using ScoreList = sw::vector<int32>;` · `using Health = int32;` 로 적은 프로퍼티가 모르는 타입 이름
         *          (`ScoreList` · `Health`)으로 남는다 — 컨테이너로도 스칼라로도 읽히지 않아 직렬화가 그 값을 쓰지 못한다(JSON 에는 `"null"`).
         *          한 겹씩 벗기다가 컨테이너 · 표에 있는 이름(`int32` · `string` · `float3` …)이 나오면 거기서 멈추고, 별칭이 아닌 타입(구조체 ·
         *          enum)에 닿으면 그것을 쓴다. 그래서 `int32` · `sw::string` 처럼 이미 알려진 별칭은 이름 그대로다.
         */
        static CXType resolvePropertyAlias( CXType type, const ParserSession& session );

        /**
         * @brief 필드 타입의 컨테이너 트리를 프로퍼티의 `_container` 에 넣습니다.
         * @return 컨테이너인데 인자를 clang 형식으로 읽지 못했으면(인자 수 부족 · 형식이 아닌 인자) 알리고 false 입니다 — 철자로 이어 가지 않습니다.
         */
        [[nodiscard]] static bool fillContainerDetails( ParsedPropertyInfo& prop, CXType fieldType, const ParserSession& session );

        /**
         * @brief PROPERTY 에 컴포넌트 핸들이 있으면 저장할 수 있는 모양인지 확인하고 타입 없는 `ComponentHandle` 로 정규화합니다. 아니면 오류를 남기고 false 입니다.
         * @details 저장할 수 있는 모양은 타입 핸들 `TComponentHandle<T>` 한 값, 또는 그 시퀀스(한 겹, `vector` 등) 입니다. 정규화하면 값 · 원소의 타입 이름은
         *          `ComponentHandle`(값 형식 `REFLECT( Value )`)이 되어 직렬화기 · 인스펙터가 그 처리기를 그대로 쓰고, 대상 `T` 는 `_handleTargetTypeName` 에 실려
         *          읽은 뒤의 연결이 타입을 확인한다. 맵 · 중첩 컨테이너 · 타입 없는 `ComponentHandle` 은 대상 타입을 확인할 자리가 없어 생성 오류다.
         *          리플렉션 구조체의 필드도 이 검사를 지난다.
         */
        [[nodiscard]] static bool resolveComponentHandleProperty( ParsedPropertyInfo& prop, CXType valueType, const ParserSession& session, const string& owner, const string& site );

        /**
         * @brief PROPERTY 에 타입 있는 에셋 참조(`AssetRef<T>`)나 `DataPath` 가 있으면 경로 칸 메타를 켭니다(`AssetRef` 는 내장 형식으로 정규화). 쓸 수 없는 모양이거나, 손으로 `AssetPath` · `AssetType` 을 달았으면 오류를 남기고 false 입니다.
         * @details 값이 대상 종류를 품으므로(`AssetRefBase`) 처리기 하나가 모든 `T` 를 읽는다. 형식이 경로 칸임을 말하므로 `AssetPath` · `AssetType` 을 칸마다 적지 않는다 —
         *          프리로드 · 핫 리로드 알림 · 참조 칸 생성 목록이 이 메타를 본다. 받는 모양은 값 하나와 한 겹 시퀀스이고, 맵 · 집합 · 중첩은 고쳐 쓸 자리를 도구가 모른다.
         */
        [[nodiscard]] static bool resolveAssetPathProperty( ParsedPropertyInfo& prop, CXType valueType, const ParserSession& session, const string& owner, const string& site );

        /**
         * @brief PROPERTY 에 카탈로그 키(`CatalogKey<T>`)가 있으면 내장 형식 `CatalogKey` 로 정규화하고 항목 종류 `T` 를 `_catalogKeyTag` 에 싣습니다. 쓸 수 없는 모양이면 오류를 남기고 false 입니다.
         * @details 값은 id 하나라(`CatalogKeyBase`) 처리기 하나가 모든 `T` 를 읽는다. 항목 종류는 인스펙터의 항목 고르기와 참조 표 대조 테스트가 본다. 받는 모양은 값 하나와 한 겹 시퀀스다
         *          (쿠커가 표의 칸 줄로 값을 찾는 모양 — 속성 하나 또는 `<item>` 목록).
         */
        [[nodiscard]] static bool resolveCatalogKeyProperty( ParsedPropertyInfo& prop, CXType valueType, const ParserSession& session, const string& owner, const string& site );

        /**
         * @brief FUNCTION 인자에 타입 핸들(`TComponentHandle<T>`)이 있으면 타입 없는 `ComponentHandle` 로 정규화하고 대상 `T` 를 싣습니다. 쓸 수 없는 모양이면 오류를 남기고 false 입니다.
         * @details 호출 쪽(인스펙터의 선택기 · 콘솔)은 타입 없는 핸들을 넘기고, 생성한 호출 썽크가 `ComponentHandleArgument::cast` 로 대상 타입을 확인해 바꾼다.
         *          확인에는 그 씬의 매니저가 들어서 컴포넌트의 비정적 메서드만 받는다(생성자 · 정적 함수 · 컴포넌트가 아닌 타입은 생성 오류다).
         *          컨테이너에 든 타입 핸들은 대상 타입을 확인할 자리가 없어 오류다. 타입 없는 `ComponentHandle` 은 예전처럼 그대로 둔다.
         *          인자 형식의 정체는 수집할 때 clang 형식으로 읽어 둔다(`ParsedParameterInfo::_bHoldsTypedHandle` · `_handleTargetTypeName`).
         */
        [[nodiscard]] static bool resolveComponentHandleParameters( ParsedFunctionInfo& method, bool bComponentOwner, const string& owner, const string& site );

        /** @brief 애노테이션이 상수 이름으로 적은 값(`MaxCount` · `Min` · `Max`)을 선언(PCH 안의 것도)에서 찾아 값으로 풉니다. */
        [[nodiscard]] static bool resolvePropertyConstants( CXCursor memberCursor, const PCHDeclarations& pchDeclarations, ParsedPropertyInfo& prop, string_view owner );
    };
} // namespace sw
