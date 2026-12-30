/**
 * @file DeclarationValidator.h
 * @brief 수집한 선언이 뜻이 맞는지 봅니다 — 어긋나면 그 헤더의 이름으로 알리고 false 입니다.
 * @details 생성 코드나 실행 중에 드러날 잘못을 생성 단계에서 멈춥니다. 고칠 곳은 늘 선언입니다.
 */
#pragma once
#include "Core/CoreMinimal.h"

#include "Programs/ReflectionParser/Parse/ParsedHeader.h"

#include <clang-c/Index.h>

namespace sw
{
    class ContainerTypeMap;
    class TypeNameMap;
    struct ParserConfig;

    /** @brief 개발 명령 · 감시 값을 단 형식이 무엇인지입니다. 개발 도구가 인스턴스를 찾는 길이 이것으로 갈린다. */
    enum class DevEntryOwner : uint8
    {
        Component, ///< 오브젝트에서 찾는다
        Subsystem, ///< 형식 이름으로 찾는다
        Extension, ///< 짝 클래스(`DevEntryExtension`) — 대상 형식에서 찾는다
        Other,     ///< 찾을 길이 없다
    };

    /** @brief 수집한 선언이 뜻이 맞는지 봅니다 — 어긋나면 그 헤더의 이름으로 알리고 false 입니다. */
    struct DeclarationValidator
    {
        /**
         * @brief 프로퍼티 애노테이션이 이름으로 가리키는 메서드가 있고 모양이 맞는지 봅니다(`RepNotify`).
         * @details 같은 타입이 선언한 메서드만 찾는다 — 생성 코드는 그 메서드를 직접 부르므로 이름이 틀리면 컴파일 오류가 엉뚱한 .gen.cpp 에서 난다.
         *          여기서 그 헤더의 이름으로 멈춘다. `RepNotify` 는 `void fn()` 또는 `void fn( const T& )`(T = 프로퍼티 타입)이다.
         */
        [[nodiscard]] static bool validateMemberFunctions( ParsedTypeInfo& type, const vector<ParsedMethodSignature>& listMethodSignature );

        /**
         * @brief 뜻이 모순인 프로퍼티 플래그 조합을 멈춥니다.
         * @details 기반이 없는 타입의 `EditCondition` · `VisibleCondition` 은 그 타입의 프로퍼티를 가리켜야 한다.
         *          `RuntimeState` 는 저작 저장만 빼고 스냅샷 · 세이브에는 쓰는 필드다. `NoSave`(어디에도 쓰지 않는다)와 함께면 어느 쪽이 이기는지
         *          선언만 보고 알 수 없고, `Required`(데이터 파일이 반드시 적는다)와 함께면 저작 파일이 쓰지 않는 칸을 필수로 요구한다.
         *          이름 · 경로 칸의 헤더 C++ 문자열 기본값은 `Required` · `NoSave` · `DefaultName` 중 하나가 있어야 하고, `DefaultName` 은 그 기본값이 있는 칸에만 단다.
         *          생성자 초기화 목록(.cpp)의 기본값은 파서가 보지 못한다 — 엔진 기본값은 헤더 초기값에 둔다.
         */
        [[nodiscard]] static bool validatePropertyFlags( const ParsedTypeInfo& type );

        /**
         * @brief 프로퍼티의 옛 이름(`PROPERTY( Alias = … )`)이 같은 타입의 지금 이름이나 다른 옛 이름과 겹치지 않는지, 두 칸의 속성 이름(`_glide` 와 `_bGlide`, `_type` 과 직접 적은 `Name = "type"`)이 겹치지 않는지 봅니다.
         * @details 이름 해시는 대소문자를 가리지 않으므로 비교도 그렇게 한다. 겹치면 저장된 칸이 어느 프로퍼티로 읽힐지 선언만 보고 알 수 없다.
         *          읽기는 지금 이름을 먼저 보지만(`PropertySerializer::findPropertyIndexByNameHash`), 그 순서에 기대는 선언은 여기서 멈춘다.
         */
        [[nodiscard]] static bool validatePropertyRedirects( const ParsedTypeInfo& type );

        /**
         * @brief 열거자 리다이렉트(`ValueAlias`)를 검사합니다. 틀리면 오류를 남기고 false 입니다.
         * @details 항목마다 `옛 이름:대상` 꼴이어야 하고, 대상은 지금 열거자여야 하며(대소문자까지 같게 적는다. 생성 코드가 그 이름으로 값을 읽는다),
         *          옛 이름은 지금 열거자가 아니어야 하고, 한 번만 적는다. 대상이 없는 리다이렉트를 버리면 선언한 이름 변경이 말없이 사라진다.
         */
        [[nodiscard]] static bool validateEnumeratorRedirects( const ParsedEnumInfo& enumInfo );

        /**
         * @brief `ENUM( Invalid = … , Count = … )` 이 적은 열거자가 있는지, `ENUM( Flags )` 의 기반 정수 형식을 읽었는지 봅니다. 틀리면 오류를 남기고 false 입니다.
         * @details 끝 표식(`_countEnumerator`)을 정한 뒤에 부른다. 없는 이름을 경고로 두면 Invalid · Count 가 없는 열거형으로 조용히 등록된다.
         *          기반 정수 형식은 비트 연산자 우산(`EnumDescGenerator::emitFlagTrait`)의 전방 선언이 쓴다.
         */
        [[nodiscard]] static bool validateEnumSentinels( const ParsedEnumInfo& enumInfo );

        /**
         * @brief 열거자 고정 글(`ENUMERATOR( Text = … )`)을 검사합니다. 틀리면 오류를 남기고 false 입니다. 끝 표식(`_countEnumerator`)을 정한 뒤에 부른다.
         * @details 하나라도 적었으면 끝 표식을 뺀 모든 열거자가 비지 않은 글을 적고 글끼리 겹치지 않아야 한다. 빠진 열거자를 열거자 이름으로 대신하면 와이어 글이 말없이 달라진다.
         */
        [[nodiscard]] static bool validateEnumeratorTexts( const ParsedEnumInfo& enumInfo );

        /**
         * @brief 열거자 값(`ENUMERATOR( Data = … )`)을 검사합니다. 틀리면 오류를 남기고 false 입니다. 끝 표식(`_countEnumerator`)을 정한 뒤에 부른다.
         * @details 형식(`ENUM( Data = … )`)과 값은 함께 적고, 끝 표식 `Count` 를 뺀 모든 열거자가 적는다. 값이 형식에 맞는지는 생성 코드의 컴파일이 본다.
         */
        [[nodiscard]] static bool validateEnumeratorData( const ParsedEnumInfo& enumInfo );

        /**
         * @brief 표시 메타를 검사하고 정리합니다 — `Units` 는 단위 표에 있어야 하고(커스텀 메타 `Units` 로 싣는다), 표에 있는 단위를 `Meta = "Units=…"` 로
         *        적으면 거절하고, `EditCondition` · `VisibleCondition` 은 하나만 적고 네 꼴 중 하나여야 하며, C 고정 배열의 원소는 컨테이너일 수 없습니다.
         * @details 여기서는 꼴만 본다. 이름은 `validatePropertyFlags`(기반이 없는 타입)와 생성된 판정 `PropertyMetadata::_pEditCondition` 의 컴파일이 본다.
         */
        [[nodiscard]] static bool applyDisplayMeta( ParsedPropertyInfo& prop, CXType fieldType, string_view site, string_view owner );

        /** @brief `Inspector` 의 낱말이 `Hidden` · `Custom` 인지 봅니다(@p bEvent 면 `Hidden` 만). 아니면 알리고 false 입니다. */
        static bool isInspectorModeAllowed( const ParsedPropertyInfo& prop, bool bEvent, string_view site, string_view owner );

        /** @brief `NonEmpty` 칸을 필수 칸(`_bRequired`)으로도 만듭니다. `Required` 를 함께 적었으면 알리고 false 입니다. 필수를 보는 다른 검사보다 먼저 부릅니다. */
        static bool applyNonEmpty( ParsedPropertyInfo& prop, string_view site, string_view owner );

        /** @brief `Interp` 는 `ReflectBuiltins.xxx` 에서 Interp 역할인 내장 타입 값 하나에만 — 컨테이너 · 비트필드 · 그 밖의 타입은 그 헤더를 멈춥니다. */
        static bool isInterpAllowed( const ParsedPropertyInfo& prop, const TypeNameMap& typeNameMap, string_view site, string_view owner );

        /**
         * @brief `PROPERTY( Watch )` 가 도움말(`Tooltip`)이 있는 수 · bool 필드 하나에 붙었는지 봅니다. 아니면 알리고 false 입니다.
         * @details 감시 값은 수 하나다(bool 은 0/1). 열거 · 글 · 컨테이너 · 접근자는 읽지 않는다. 그런 값은 `FUNCTION( Watch )` 로 둔다.
         */
        static bool isWatchAllowed( const ParsedPropertyInfo& prop, CXType valueType, string_view site, string_view owner );

        /**
         * @brief `RuntimeState` 칸의 형식이 상태 직렬화 · 상태 해시가 실을 수 있는 것인지 봅니다 — 내장 타입도 컨테이너도 `ReflectBuiltins.xxx` 의 State 역할이 있어야 합니다.
         * @details 실행 중에야 FATAL 로 드러나던 것(`StateIO::reflected` · `Component::hashCombineState`)을 생성 단계에서 멈춘다. 열거 · 반사 구조체는 여기서 통과한다.
         */
        static bool isRuntimeStateAllowed( const ParsedPropertyInfo& prop, const TypeNameMap& typeNameMap, const ContainerTypeMap& containerTypeMap, string_view site, string_view owner );

        /**
         * @brief 시간 길이(`Duration`) 칸(값 · 컨테이너 원소)이 `PROPERTY( Units = … )` 로 시간 단위를 적었는지 봅니다. 없으면 알리고 false 입니다.
         * @details JSON · XML · 인스펙터 · Min · Max 의 수가 그 단위다(`PropertySerializer::readKeyUnitDuration`). 칸 이름에서 단위를 짐작하지 않는다(언리얼 `ForceUnits`).
         *          시간 길이인지는 형식 철자가 아니라 정체(`typeidentity::kDuration`)로 본다 — @p valueType 은 칸의 값 형식이다.
         */
        static bool isDurationUnitDeclared( const ParsedPropertyInfo& prop, CXType valueType, string_view site, string_view owner );

        /**
         * @brief 시간 길이 칸의 멤버 이름과 리플렉션 이름(데이터 키)이 단위 낱말(`Seconds` · `Ms` …)로 끝나지 않는지 봅니다. 끝나면 알리고 false 입니다.
         * @details 단위는 `Units` 하나가 정한다. 이름 꼬리는 `Units` 와 어긋나도 아무도 모르고(`Units = ms` 인 `_delay`), 단위를 바꾸면 데이터 키까지 옮겨야 한다.
         *          언리얼 `ForceUnits` 칸도 이름에 단위를 붙이지 않는다.
         */
        static bool isDurationNameWithoutUnit( const ParsedPropertyInfo& prop, CXType valueType, string_view site, string_view owner );

        /**
         * @brief `PROPERTY( WriteTarget )` 가 `DataPath` 칸(값 하나 · 한 겹 시퀀스)에 붙었는지 봅니다. 다른 칸이면 알리고 false 입니다.
         * @details 쓰는 자리는 종류 없는 파일 · 폴더다. `AssetRef<T>` 는 있는 에셋을 가리키므로 쓰는 자리가 될 수 없다. `resolveAssetPathProperty` 뒤에 부른다.
         */
        static bool isWriteTargetAllowed( const ParsedPropertyInfo& prop, string_view site, string_view owner );

        /**
         * @brief 서버 버스 본문 타입(`kBusVersion`)이 모듈 내보내기 매크로를 달았는지 봅니다. 아니면 알리고 false 입니다.
         * @details `ServerBusTopic<T>` 는 `T::StaticType()` 을 부르고, 그 정의는 `T` 를 선언한 모듈의 `.gen.cpp` 에 있다. 내보내기가 없으면
         *          다른 모듈(서버 키트)의 링크에서야 미해결 기호로 드러난다. C++ 형식으로는 막을 수 없다. 내보내기 여부를 보는 타입 특성이 없고,
         *          리눅스의 visibility 는 컴파일에 드러나지 않는다. 생성기는 AST 의 속성을 보므로 여기서 막는다.
         *          파서는 Base · 키트 매크로를 속성으로 읽는다(값은 대상의 컴파일 정의 그대로다(`ReflectionParser.target.rsp`). 리눅스는 늘 visibility 다).
         *          모듈 경계를 넘지 않는 타깃(`--module-local`: 실행 파일 · 게임 모듈)은 보지 않는다.
         */
        [[nodiscard]] static bool validateBusBodyExport( const ParsedTypeInfo& type, bool bBusBody, bool bExported, bool bModuleLocal );

        /** @brief `REFLECT( TickMode = … )` 의 철자가 `Batch` · `Task` · `Main` 중 하나인지 봅니다(엔진 `TickMode` 열거자와 같은 철자 — 생성 코드가 그대로 쓴다). */
        [[nodiscard]] static bool validateTickMode( const ParsedTypeInfo& type );

        /**
         * @brief `REFLECT( Value )` 형식에 값 하나와 어긋나는 선언이 없는지 봅니다. 있으면 알리고 false 입니다.
         * @details 값 형식은 칸으로 풀지 않으므로 칸 · 기반 · 읽기 검사 · 저장 판을 적어도 아무도 읽지 않는다. 만들지 않는 형식(Abstract · Static · Interface)과 배포가 모르는 형식(DevReflect)은 실을 값이 없다.
         *          빠진 멤버(`toText` …)와 바이트로 실을 수 없는 배치는 생성 코드의 `ReflectValueOpsOf` 가 컴파일에서 막는다.
         */
        [[nodiscard]] static bool validateValueType( const ParsedTypeInfo& type );

        /**
         * @brief 개발 명령 · 감시 값(`FUNCTION( DevCommand | Watch | WallWatch )` · `PROPERTY( Watch )`)의 도움말 · 서명과 그것을 단 형식을 봅니다. 틀리면 알리고 false 입니다.
         * @details 개발 도구(`ReflectedDevEntrySubsystem`)는 형식 이름으로 인스턴스를 찾는다. 그래서 컴포넌트가 아니면 이름이 형식 이름과 같은 서브시스템이어야 한다.
         *          짝 클래스(`DevEntryExtension`)는 대상의 인스턴스를 얹어 부르므로 어느 쪽도 아니어도 된다. 부를 때마다 새로 만드는 객체라 필드 감시 값은 받지 않는다.
         *          이름 없는 개발 명령은 `exec` 가 오브젝트 이름으로 찾아 도움말 줄도 형식 조건도 없다. 필드 감시 값의 형식은 `isWatchAllowed` 가 본다.
         * @param subsystemName 형식이 선언한 `kSubsystemName` 의 글. 선언이 없거나 글 리터럴이 아니면 비어 있다
         */
        [[nodiscard]] static bool validateDevEntries( const ParsedTypeInfo& type, DevEntryOwner owner, string_view subsystemName );

        /**
         * @brief 멤버에 붙은 애노테이션이 REFLECT 타입 안에 있는지 봅니다. 아니면 알리고 false 입니다.
         * @param pMacroName 멤버 쪽 매크로 이름(오류 메시지용)
         */
        static bool isInsideReflectType( CXCursor member, const utf8* pMacroName );
    };
} // namespace sw
