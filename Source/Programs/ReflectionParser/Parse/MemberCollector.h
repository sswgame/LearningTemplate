/**
 * @file MemberCollector.h
 * @brief REFLECT 타입 하나의 멤버(베이스 · PROPERTY · FUNCTION · 이벤트 · 생성자 · BODY 마커)를 한 번의 자식 순회로 모읍니다.
 * @details 오류가 나도 순회를 멈추지 않습니다 — 한 번의 실행이 그 타입의 오류를 모두 알립니다. 오류 난 멤버는 수집 함수가 목록에
 *          넣기 전에 돌아오므로 반쯤 찬 DTO 가 코드젠에 들어가지 않고, `hasError` 가 헤더를 실패로 만듭니다.
 */
#pragma once
#include "Core/CoreMinimal.h"

#include "Programs/ReflectionParser/Parse/ParsedHeader.h"
#include "Programs/ReflectionParser/Run/ParserSession.h"

#include <clang-c/Index.h>

namespace sw
{
    class PCHDeclarations;
    class SourceTokenReader;

    /** @brief REFLECT 타입 하나의 멤버를 모으는 상태입니다. 만들고 `collect` → `validate` → `synthesizeDefaultConstructor` 순으로 부릅니다. */
    class MemberCollector
    {
    public:
        MemberCollector( ParsedTypeInfo& type, const ParserSession& session, const SourceTokenReader& tokenReader, const PCHDeclarations& pchDeclarations );

        /** @brief @p recordCursor 의 자식을 돌며 멤버를 모읍니다. */
        void collect( CXCursor recordCursor );
        /** @brief 멤버를 다 모은 뒤의 검증입니다. 메서드는 프로퍼티 뒤에 선언될 수 있어 이름으로 가리키는 애노테이션은 여기서 대조합니다. */
        void validate( CXCursor recordCursor );

        [[nodiscard]] bool hasError() const noexcept { return _bHasError == SW_TRUE; }
        [[nodiscard]] bool isBodyFound() const noexcept { return _bBodyFound == SW_TRUE; }
        /** @brief 몸통이 `REFLECT_BODY( DevReflect )` 입니다. */
        [[nodiscard]] bool isBodyDevReflect() const noexcept { return _bBodyDevReflect == SW_TRUE; }

        static bool isDerivedFromComponent( CXCursor cursor, const ParserConfig& config );

        /**
         * @brief 생성자를 하나도 선언하지 않은 타입(집합체 등)에 `$ctor()` 를 더합니다.
         * @details libclang 은 암시 생성자를 자식 커서로 내지 않아 `collectConstructor` 가 이 타입들을 놓친다. 그러면 `$ctor` 로 만들어 쓰는 곳(설정 창, 스키마 이행)이
         *          이 타입만 못 만든다. 기본 생성이 불가능한 타입(참조 멤버 · 기본 생성자 없는 베이스)인지는 파서가 알 수 없어, 생성 코드가 `if constexpr` 로 가린다.
         */
        void synthesizeDefaultConstructor();

    private:
        /**
         * @brief 베이스 클래스 정규 이름을 부모로 기록합니다. ParsedTypeInfo 는 부모 하나만 담습니다(단일 상속 체인).
         * @details PropertyInfo 의 오프셋 접근과 캐스트는 "리플렉션 부모는 항상 파생 객체의 byte offset 0 에 있다"는 전제로 동작합니다.
         *          비가상 베이스가 하나뿐이면 C++ ABI 가 offset 0 을 보장하지만, 두 번째 이후 베이스와 가상 베이스는 그렇지 않습니다.
         *          부모 사슬을 따라 `void*` 로 넘기는 접근(칸 오프셋 · 함수 호출)은 포인터 보정을 하지 않아 그런 베이스를 거치면 잘못된 주소가 됩니다. 그래서 `REFLECT` 타입은 비가상 베이스를 하나까지만 받고,
         *          베이스가 `REFLECT()` 인지와 상관없이 둘째 베이스와 가상 베이스를 생성 오류로 막습니다. 인터페이스는 컴포넌트로 나눠 조합합니다.
         */
        void collectBase( CXCursor cursor );
        /** @brief `PROPERTY()` 가 붙은 멀티캐스트 델리게이트 필드를 이벤트로 수집합니다. */
        void collectEvent( CXCursor cursor, const string& spelling, CXType fieldType );
        /** @brief 필드 선언에서 PROPERTY 메타를 수집합니다. 멀티캐스트 델리게이트면 이벤트로 수집합니다. @p spelling 은 `recordField` 가 찾은 비어 있지 않은 PROPERTY 철자입니다. */
        void collectField( CXCursor cursor, const string& spelling );
        /**
         * @brief `PROPERTY( Flatten )` 멤버의 구조체가 선언한 칸 · 상태 선언을 이 타입의 것으로 모읍니다. 이름은 그대로이고 값 자리만 경로(`_melee._reach`)가 된다.
         * @details 데이터 이름 · 저장 키 · 배치 해시는 칸 이름 · 형식 · 순서로 정해지므로 바깥에 바로 선언한 것과 같다. 구조체는 이 타입 안에 선언한 `REFLECT()` 만 받는다 — 다른 헤더의 것이면
         *          그 헤더가 바뀌어도 이 산출물이 다시 나오지 않고, 이름이 겹칠지 여기서 볼 수 없다.
         */
        void collectFlattened( CXCursor cursor );
        /** @brief 펼친 칸 가운데 `FlattenAfter` 를 적은 것을 그 칸 바로 뒤로 옮기고, 자리가 없거나 멤버 이름이 겹치면 오류를 냅니다. 바깥 칸이 뒤에 선언될 수 있어 멤버를 다 모은 뒤에 부른다. */
        void orderFlattened( CXCursor recordCursor );
        /**
         * @brief 값 참조를 돌려주는 메서드에 붙은 PROPERTY 를 "값이 객체 밖에 있는 프로퍼티" 로 수집합니다.
         * @details 값은 객체 안의 필드가 아니라 메서드가 돌려주는 자리에 있습니다(씬 컴포넌트의 로컬 TRS 는 트랜스폼 저장소의 칸).
         *          코드젠은 오프셋 대신 그 메서드를 부르는 접근자를 `PropertyInfo::_pValueAccessor` 에 넣습니다. 그래서 직렬화기 ·
         *          인스펙터 · 비교 도구는 바뀐 것 없이 그 자리를 읽고 씁니다.
         *
         *          모양을 여기서 막습니다. 인자 없는 비정적 메서드여야 하고, 돌려주는 것은 const 가 아닌 lvalue 참조여야 합니다 —
         *          값으로 돌려주면 쓸 자리가 없습니다. 비트필드 · 컨테이너는 받지 않습니다(컨테이너 래퍼 코드젠이 필드 이름을 씁니다).
         */
        void collectAccessorProperty( CXCursor cursor, const string& spelling );
        /** @brief 필드 · 접근자 프로퍼티가 함께 거치는 끝 단계입니다(핸들 · 경로 · 카탈로그 키 풀이, 보간 · 런타임 상태 · 표시 메타 검사). 틀리면 false 이고 알림은 이미 했습니다. */
        [[nodiscard]] bool resolveAndValidateProperty( ParsedPropertyInfo& prop, CXType valueType, const string& owner ) const;
        /** @brief REFLECT 타입은 사용자 · 암시 생성자를 자동 등록합니다(FUNCTION 불필요). 복사 · 이동 · 삭제된 것은 뺍니다. */
        void collectConstructor( CXCursor cursor, const string& functionSpelling );
        /** @brief FUNCTION 이 붙은 메서드를 수집합니다. */
        void collectMethod( CXCursor cursor, const string& functionSpelling );
        /**
         * @brief `FUNCTION( TestCallable )` 메서드를 개발 구성 목록(`ParsedTypeInfo::_listDevMethod`)에 모읍니다. 인자 · 반환 형식은 읽지 않는다(반사하지 않는다).
         * @details 비공개여도 된다 — 생성 코드는 `REFLECT_BODY()` 가 연 `DescProvider` 안에서 `&Self::이름` 으로 서명을 읽고 부른다.
         */
        void collectDevMethod( CXCursor cursor );
        /** @brief 개발 메서드의 이름이 이 타입의 다른 메서드와 겹치지 않는지 봅니다(이름 하나로 찾는다). */
        [[nodiscard]] bool validateDevMethods() const;
        /** @brief 메서드의 이름 · 인자 타입을 적어 둡니다. FUNCTION 이 없어도 — `RepNotify` 처럼 애노테이션이 이름으로 가리킬 수 있다. */
        void recordMethodSignature( CXCursor cursor, const string& name );
        /**
         * @brief 인터페이스 선언(`REFLECT( Interface )`)과 포트(`PROPERTY( Interface )`)를 봅니다. 인터페이스는 데이터 멤버 · 기반 · 내보내기가 없어야 하고,
         *        내보내기는 같은 인터페이스를 두 번 적지 않으며 포트 멤버의 형식이 그 인터페이스를 이어야 합니다(포트 기반에서 정규 이름을 찾는다).
         */
        [[nodiscard]] bool validateInterfaces();
        /** @brief 데이터 멤버 하나의 상태 선언입니다(`PROPERTY` 의 인자가 정한다). */
        enum class StateDeclaration : uint8
        {
            None = 0,  ///< 적지 않았다
            Property,  ///< 리플렉션 칸 — 역할이 어느 길로 싣는지 정한다
            Custom,    ///< `PROPERTY( CustomSave )` — 주인의 손 직렬화(`serializeState` · `serializeGameState`)가 싣는다. 배포에는 칸이 없고 개발 구성 칸이 될 수 있다
            NoSave,    ///< `PROPERTY( NoSave )` — 싣지 않는다. 배포에는 칸이 없고 개발 구성 칸이 될 수 있다(`classifyDevProperty`)
            Interface, ///< `PROPERTY( Interface = I )` — 인터페이스 포트. 칸이 아니고 개발 구성 칸도 없다
            Flatten    ///< `PROPERTY( Flatten )` — 안쪽 구조체의 멤버가 제 선언대로 이 형식의 멤버가 된다(`collectFlattened`)
        };
        /** @brief 이 타입이 선언한 데이터 멤버 하나입니다(PROPERTY 여부와 무관). */
        struct CollectedField
        {
            string           _name{};
            string           _ownerPath{}; ///< 펼친 구조체의 멤버면 바깥 멤버의 경로다(`ParsedPropertyInfo::_ownerPath`)
            CXCursor         _cursor{};    ///< 그 멤버의 선언 — 개발 구성 칸을 만들 때 다시 읽는다(`collectDevProperties`, 같은 번역 단위가 살아 있는 동안)
            CXType           _type{};
            StateDeclaration _declaration{ StateDeclaration::None };
            /** @brief `[[maybe_unused]]` 비트 필드다(남는 비트). 값이 없어 상태 선언을 묻지 않는다 — 이름으로 가르지 않는다. */
            bool _bUnusedBits{ false };
        };

        /** @brief 데이터 멤버 하나를 적어 두고(이름 · 형식 · 상태 선언) 그 상태 선언을 돌려줍니다. `Property` 는 바로 칸으로 모으고(`collectField`), 단독 상태 선언은 검증 뒤 `collectDevProperties` 가 본다. */
        StateDeclaration recordField( CXCursor cursor, string& outSpelling );
        /** @brief 단독 상태 선언 멤버가 개발 구성 칸이 되는 꼴입니다(`classifyDevProperty`). */
        enum class DevPropertyCategory : uint8
        {
            None = 0, ///< 칸이 되지 않는다(참조 · const · C 배열 · 여러 비트 비트 필드, 기반 · RemovedField 와 같은 이름, 매크로가 바꾼 이름)
            Value,    ///< 평범한 값(수 · bool · `ENUM()` · 글 · 그 `vector`, 1 비트 비트 필드) — 형식 이름 · 컨테이너 정보가 있어 `getValue<T>` 로 읽는다
            Opaque    ///< 그 밖의 형식(포인터 · 스마트 포인터 · 원자 · `DevCounter` · 반사 안 된 구조체 · 맵) — 자리만 있어 `getValuePointer<T>` 로 읽는다
        };

        /**
         * @brief 상태를 싣는 형식(컴포넌트, `RuntimeState` · `SaveGame` 칸을 가진 형식)의 값 멤버가 모두 상태 선언을 가졌는지 봅니다.
         * @details 선언 없는 멤버는 저장 · 스트리밍 · 되돌리기 · 핫 리로드에서 조용히 빠진다 — 새 멤버가 어느 쪽인지 적지 않으면 생성이 멈춘다. `PROPERTY( CustomSave )` 는 이 형식이나
         *          기반에 `serializeState` · `serializeGameState` 가 있어야 한다. 상태를 싣지 않는 형식에서 단독 `NoSave` 는 개발 구성 칸이 되는 멤버에만 적고
         *          (`classifyDevProperty`), 단독 `CustomSave` 는 적지 않는다(뜻이 없는 선언이 남지 않게).
         *          `CustomSave` 멤버의 형식(컨테이너면 원소)은 `REFLECT( DevReflect )` 를 단다 — 손으로 싣는 값도 개발 화면에서 보이게(표지를 달 수 없는 층은 `ParserConfig::isDevStateExempt`).
         */
        [[nodiscard]] bool validateStateDeclarations( CXCursor recordCursor );
        /** @brief 단독 상태 선언 멤버 @p field 가 개발 구성 칸이 되는 꼴입니다. @p listBaseFieldName 은 기반 클래스들의 데이터 멤버 이름입니다. 오류를 내지 않는다. */
        DevPropertyCategory classifyDevProperty( const CollectedField& field, const vector<string>& listBaseFieldName ) const;
        /**
         * @brief 상태 선언 멤버(`NoSave` · `CustomSave` 단독)와 `REFLECT( DevReflect )` 형식의 선언 없는 멤버를 개발 구성 칸(`ParsedTypeInfo::_listDevProperty`)으로 모읍니다.
         * @details 판정은 `classifyDevProperty` 하나다. 평범한 값은 형식 · 컨테이너 정보까지, 그 밖의 형식은 자리(오프셋)와 형식 이름만 든 칸이 된다.
         *          기반 클래스 · `RemovedField` 와 이름이 같은 멤버는 표지로 둔다 — `requireCodeProperty` 가 병합 목록을 먼저 찾아 기반의 같은 이름 칸을 돌려줄 수 있다.
         *          언리얼은 `UPROPERTY` 없는 멤버를 반사하지 않고 `Transient` 도 칸으로 둔다. 여기는 배포 등록 비용 0 을 지키려고 칸을 개발 구성에만 낸다(사용자 결정 2026-12-20:
         *          개발 구성 비용은 감수하고 friend · getter 대신 칸으로 읽는다).
         */
        void collectDevProperties( CXCursor recordCursor );
        /** @brief 함수 꼴 멤버 하나 — 마커 · 생성자 · 메서드로 나눕니다. */
        void collectFunctionMember( CXCursor cursor, CXCursorKind cursorKind );
        /**
         * @brief REFLECT 타입 멤버를 한 번의 자식 순회로 수집합니다.
         * @details 오류가 나도 순회를 멈추지 않는다 — 한 번의 실행이 그 타입의 오류를 모두 알린다. 오류 난 멤버는 수집 함수가 목록에
         *          넣기 전에 돌아오므로 반쯤 찬 DTO 가 코드젠에 들어가지 않고, `_bHasError` 가 헤더를 실패로 만든다.
         */
        static CXChildVisitResult memberCollectVisitor( CXCursor cursor, CXCursor, CXClientData data );

    private:
        ParsedTypeInfo*               _pType;
        const ParserSession*          _pSession;
        const SourceTokenReader*      _pTokenReader;
        const PCHDeclarations*        _pPCHDeclarations;
        vector<ParsedMethodSignature> _listMethodSignature;   ///< FUNCTION 여부와 무관하게 이 타입이 선언한 메서드(애노테이션이 이름으로 가리킬 때 대조)
        string                        _subsystemName;         ///< `kSubsystemName` 멤버의 글(글 리터럴이 아니면 빈다) — 개발 명령 · 감시 값이 있는 서브시스템의 이름 검사
        vector<CollectedField>        _listMember;            ///< PROPERTY 여부와 무관하게 이 타입이 선언한 데이터 멤버 — 인터페이스 상태 검사 · 포트 형식 찾기 · 상태 선언 검사
        uint8                         _bSkipConstructors : 1; ///< Abstract / Static 타입은 생성할 수 없다(Unreal UCLASS(Abstract))
        uint8                         _bBodyFound        : 1;
        uint8                         _bHasError         : 1;
        uint8                         _bBusBody          : 1; ///< `kBusVersion` 멤버가 있다(서버 버스 본문 타입)
        uint8                         _bExported         : 1; ///< 레코드에 dllexport · dllimport · visibility 속성이 있다(모듈 내보내기 매크로)
        uint8                         _bBodyDevReflect   : 1; ///< 몸통 지정자가 `DevReflect` 다
        [[maybe_unused]] uint8        _reserved          : 2;
    };
} // namespace sw
