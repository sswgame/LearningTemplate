/**
 * @file ReflectionValidation.h
 * @brief 검증 함수(데이터 검증 등록 `DataValidator` · `REFLECT( ReadValidate = fn )` · 이름 칸 검사)를 돌려 결과를 모읍니다.
 * @details 검증 함수는 문제를 `context.addError` · `addWarning` 으로 적기만 합니다. 값을 고치거나 로드를 멈추지 않습니다.
 *          데이터 검증은 에디터 데이터 검증이다(로드 · 저장 · 인스펙터 · 맵 검사). 본문은 개발 모듈이 `DataValidator` 목록에 올리고 배포는 그 모듈을 짓지 않는다
 *          (언리얼 DataValidation 의 `UEditorValidatorBase` 자리). `ReadValidate` 는 같은 타입의 `void fn( ValidationContext& ) [const]` 이고 배포에서도 도는 읽기 검사다. 스키마 결합형 읽기 끝과 세이브 읽기가
 *          오류면 거절한다(언리얼 `NetSerialize` 의 `bOutSuccess` 자리). 읽기 거절은 `validateRead` 로 읽기 검사만 돌려 두 구성이 같은 답을 낸다.
 *          결과 표(`Dev/Engine/Object/GameObject/Serialization/SceneValidationIssuesSubsystem.h`)와 고침도 개발 전용이다.
 */
#pragma once
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreMinimal.h"
#include "Core/Log/LogRecord.h"
#include "Core/String/Name/hashed_string.h"

namespace sw
{
    struct TypeInfo;
    struct TypeResolver;
} // namespace sw

namespace sw
{
    /**
     * @brief 검증 결과의 안전한 고침입니다 — 그 오브젝트의 한 프로퍼티를 한 값(프로퍼티 텍스트 형식)으로 바꾼다. 데이터일 뿐이고 적용은 맵 검사 패널이 한다(되돌리기 한 단계).
     * @details 값이 분명할 때만 둔다(기본값으로 되돌리기 · 런타임이 이미 쓰는 값을 적기). 모호하거나 데이터를 잃을 수 있는 결과는 고침 없이 적는다.
     *          언리얼 Map Check 의 수정 가능 메시지 · Godot 의 구성 경고 빠른 수정과 같은 자리다.
     */
    struct ValidationPropertyEdit
    {
        hashed_string _propertyName; ///< 바꿀 프로퍼티(비면 고침 없음). 적을 때 비우면 검증 범위의 프로퍼티다
        string        _valueText;    ///< 그 프로퍼티의 텍스트 값(`PropertySerializer::formatPropertyText` 와 같은 형식)
        string        _description;  ///< 패널 단추 툴팁 · 되돌리기 이름("Set Radius to 6 m")

        /** @brief 고칠 프로퍼티가 있으면 true 입니다. */
        bool isValid() const noexcept { return _propertyName.empty() == false; }

        bool operator==( const ValidationPropertyEdit& other ) const { return _propertyName == other._propertyName && _valueText == other._valueText && _description == other._description; }
        bool operator!=( const ValidationPropertyEdit& other ) const { return ( *this == other ) == false; }
    };

    /** @brief 검증 결과 하나입니다. */
    struct ValidationIssue
    {
        ValidationPropertyEdit _fix; ///< 안전한 고침. `_fix.isValid()` 가 false 면 손으로 고친다
        string                 _message;
        string                 _sourceLabel;  ///< 어느 오브젝트(이름 · 경로)에서 났는가 — 부르는 쪽이 정한다
        hashed_string          _typeName;     ///< 검증 함수가 속한 타입(FQN)
        hashed_string          _propertyName; ///< 프로퍼티 검증이면 그 이름, 타입 검증이면 비어 있다
        uint64                 _sourceID{ 0 };
        uint64                 _componentID{ 0 };              ///< 출처 오브젝트 안에서 검증한 컴포넌트의 id(0 은 컴포넌트가 아님). 같은 타입 컴포넌트가 여럿이어도 고침이 그 컴포넌트에 간다
        uint32                 _line{ 0 };                     ///< 출처 안의 줄(1 부터, 0 은 모름). `report` 가 `출처:줄:` 로 낸다
        const utf8*            _pLogID{ nullptr };             ///< 로그 id(`"영역.사건"` 글자 상수). 리플렉션 검증 함수가 적은 것은 비어 있다
        LogLevel               _severity{ LogLevel::Warning }; ///< `addError` 는 Error, `addWarning` 은 Warning 만 적는다(`report` 가 이 수준으로 로그를 낸다)

        /** @brief 모든 칸이 같으면 true 입니다. 로그 id 는 글자로 견준다(같은 id 도 번역 단위마다 주소가 다를 수 있다). 결과 표가 같은 결과로 바꾸는 검증을 바뀜으로 세지 않으려고 쓴다. */
        bool operator==( const ValidationIssue& other ) const
        {
            const bool bSameLogID = _pLogID == other._pLogID || ( _pLogID != nullptr && other._pLogID != nullptr && string_view{ _pLogID } == string_view{ other._pLogID } );
            return bSameLogID && _fix == other._fix && _message == other._message && _sourceLabel == other._sourceLabel && _typeName == other._typeName &&
                   _propertyName == other._propertyName && _sourceID == other._sourceID && _componentID == other._componentID && _line == other._line && _severity == other._severity;
        }
        bool operator!=( const ValidationIssue& other ) const { return ( *this == other ) == false; }
    };
} // namespace sw

namespace sw
{
    /**
     * @brief 검사가 결과를 적는 곳입니다. 지금 어느 타입 · 프로퍼티를 보는지는 돌리는 쪽(`ReflectionValidation`)이 채웁니다.
     * @details 검사 결과 형식은 이것 하나다(언리얼 `IsDataValid( FDataValidationContext& )`). 컴포넌트 검증 함수, 데이터 에셋 검사(`void validate( ValidationContext& ) const`),
     *          캐릭터 데이터 검사가 모두 여기에 적고, 부르는 쪽이 `report` 로 로그에 내거나 목록을 보인다(에디터).
     */
    class SW_API ValidationContext
    {
    public:
        ValidationContext();
        /** @brief 출처 이름(파일 · 에셋 id)을 정해 만듭니다. `report` 가 줄마다 앞에 붙인다. */
        explicit ValidationContext( string_view sourceLabel );

        /** @brief 문제를 적습니다(로드 · 저장은 계속된다). */
        void addError( string_view message );
        /** @brief 경고를 적습니다. */
        void addWarning( string_view message );
        /**
         * @brief id 가 붙은 오류를 적습니다. @p pLogID 는 `"영역.사건"` 꼴의 글자 상수이고(`SW_LOG_ERROR_ID` 와 같다), 글은 `formatInto` 서식(`%#`)입니다.
         * @details 테스트는 글이 아니라 id 로 찾는다(`SW_EXPECT_LOG`). 출처 이름은 적지 않는다 — `report` 가 붙인다.
         */
        template <typename... Args>
        void addError( const utf8* pLogID, string_view format, Args&&... args )
        {
            addFormatted( LogLevel::Error, pLogID, format, std::forward<Args>( args )... );
        }
        /**
         * @brief 문서 안 위치(원소 이름)가 붙은 오류를 적습니다. 글은 `<원소> 글` 꼴이고, @p elementName 이 비면 `<?>` 입니다. @p pLogID 는 위와 같다.
         * @details 데이터 파일을 손으로 읽는 곳(XML 원소)이 어느 원소에서 틀렸는지 보이려고 둔다. 문맥은 문서 형식을 모르므로 이름만 받는다.
         */
        void addElementError( const utf8* pLogID, string_view elementName, string_view message );
        /** @brief id 가 붙은 경고를 적습니다(규칙은 위와 같다). */
        template <typename... Args>
        void addWarning( const utf8* pLogID, string_view format, Args&&... args )
        {
            addFormatted( LogLevel::Warning, pLogID, format, std::forward<Args>( args )... );
        }
        /** @brief 출처의 줄 @p line(1 부터, 0 은 모름)에서 난 오류 @p message 를 적습니다. 글은 서식을 풀지 않는다. `report` 가 `출처:줄: 글` 로 낸다. */
        void addErrorAtLine( const utf8* pLogID, uint32 line, string_view message ) { add( LogLevel::Error, pLogID, message, ValidationPropertyEdit{}, line ); }
#if !defined( SW_SHIPPING )
        /** @brief 안전한 고침이 있는 문제를 적습니다. @p fix 의 프로퍼티가 비면 지금 범위의 프로퍼티입니다. 고침은 맵 검사 패널의 데이터라 배포 구성에는 선언이 없다(배포 코드는 부르지 못한다). */
        void addErrorWithFix( const string_view message, const ValidationPropertyEdit& fix ) { add( LogLevel::Error, nullptr, message, fix ); }
        /** @brief 안전한 고침이 있는 경고를 적습니다. 개발 전용이다. */
        void addWarningWithFix( const string_view message, const ValidationPropertyEdit& fix ) { add( LogLevel::Warning, nullptr, message, fix ); }
#endif

        /** @brief 적힌 결과입니다. */
        const vector<ValidationIssue>& getIssues() const noexcept { return _listIssue; }
        /** @brief 오류가 하나라도 있으면 true 입니다. */
        bool hasError() const noexcept;
        /** @brief 로그 id 가 @p pLogID 인 결과의 수입니다. 글자로 대조한다(같은 id 도 번역 단위마다 주소가 다를 수 있다). 테스트가 글 대신 id 로 센다. */
        [[nodiscard]] uint32 countWithLogID( const utf8* pLogID ) const;
        /** @brief 결과를 비웁니다(출처 · 범위는 그대로). */
        void clear() { _listIssue.clear(); }
        /** @brief 결과를 모두 로그로 냅니다(오류는 Error, 경고는 Warning, 줄 앞에 출처 이름). id 가 없는 결과는 `Validation.Issue` 다. 오류가 없으면 true 입니다. */
        [[nodiscard]] bool report() const;
        /** @brief 결과 글을 한 줄에 하나씩 이어 붙입니다(사람이 읽는 메시지 · 상태 줄에 붙일 때). */
        [[nodiscard]] string joinMessages() const;
        /** @brief 출처 이름입니다. */
        const string& getSourceLabel() const noexcept { return _sourceLabel; }

        /**
         * @brief @p value 를 검사하고(`void validate( ValidationContext& ) const`) 결과를 로그로 냅니다. 오류가 없으면 true 입니다.
         * @details 검사 한 번 · 로그 한 번을 부르는 자리(로더 · 서브시스템이 받는 설정)가 쓴다. 결과 목록을 보이는 자리(에디터)는 문맥을 직접 만든다.
         */
        template <typename T>
        [[nodiscard]] static bool validateAndReport( const T& value, const string_view sourceLabel )
        {
            ValidationContext context( sourceLabel );
            value.validate( context );
            return context.report();
        }
        /**
         * @brief @p value 를 검사하고 오류가 있으면 오류 값으로 돌려줍니다(`toExpected`). 결과를 오류 값으로 흘려보내는 자리(설정 읽기 · 쿡 · 자동화 단계)가 쓴다.
         */
        template <typename T>
        [[nodiscard]] static expected<void> validateToExpected( const T& value, const string_view sourceLabel )
        {
            ValidationContext context( sourceLabel );
            value.validate( context );
            return context.toExpected();
        }
        /** @brief 오류가 없으면 빈 값, 있으면 `InvalidArgument` 오류 값입니다. 오류 글(`detail`)은 출처 이름과 결과 글(`joinMessages`)이다. */
        [[nodiscard]] expected<void> toExpected() const;

        /** @brief 결과에 붙일 출처(오브젝트)입니다. 컴포넌트 id 는 비운다(`setSourceComponent`). */
        void setSource( uint64 sourceID, string_view sourceLabel );
        /** @brief 출처 오브젝트 안에서 지금 검증하는 컴포넌트의 id 입니다(0 은 컴포넌트가 아님). 결과가 이 id 를 들어 고침이 같은 타입의 다른 컴포넌트에 가지 않는다. */
        void setSourceComponent( uint64 componentID ) { _componentID = componentID; }
        /** @brief 지금 돌리는 검증 함수의 타입 · 프로퍼티입니다(`ReflectionValidation` 이 부른다). */
        void setScope( const hashed_string& typeName, const hashed_string& propertyName );

    private:
        template <typename... Args>
        void addFormatted( const LogLevel severity, const utf8* pLogID, const string_view format, Args&&... args )
        {
            StringBuilder<constant::buffer::kMax256> builder;
            builder.appendFormat( format, std::forward<Args>( args )... );
            add( severity, pLogID, builder.view(), ValidationPropertyEdit{} );
        }
        void add( LogLevel severity, const utf8* pLogID, string_view message, const ValidationPropertyEdit& fix, uint32 line = 0 );

    private:
        vector<ValidationIssue> _listIssue;
        string                  _sourceLabel;
        hashed_string           _typeName;
        hashed_string           _propertyName;
        uint64                  _sourceID;
        uint64                  _componentID;
    };
} // namespace sw

namespace sw
{
    /** @brief 타입의 검증 함수를 돌립니다. */
    struct SW_API ReflectionValidation
    {
        /**
         * @brief 인스턴스를 검증합니다 — 프로퍼티 검증(상속분 포함), 값으로 든 반사 구조체 · 그 시퀀스의 원소까지 내려가고, 타입 검증은 기반부터.
         * @details 에디터 데이터 검증이다(로드 · 저장 · 인스펙터 · 맵 검사). 배포에는 데이터 검증 등록이 없어 읽기 검사만 남으므로, 읽은 값을 거절하는 자리는 `validateRead` 를 쓴다.
         * @return 이번에 적힌 결과 수
         */
        static uint32 validateObject( const TypeInfo& type, const void* pInstance, ValidationContext& context );
        /**
         * @brief 읽기 검사(`REFLECT( ReadValidate )`)만 돌립니다 — 값으로 든 구조체 · 그 시퀀스 원소까지 내려가고 기반부터. 배포와 개발 구성이 같은 답을 낸다.
         * @details 세이브 · 네트워크에서 읽은 값을 거절할지 정하는 자리가 쓴다(`FightingMatch::serializeState`, 스키마 결합형 읽기 끝은 스키마가 같은 함수를 부른다).
         *          결과를 값으로 돌려준다. 문맥을 받아 채우게 하면 부르는 쪽이 반환을 버리고 `hasError` 를 따로 묻는 꼴이 퍼지고, 검사는 끝에 문맥의 범위를 비우므로 부르는 쪽 문맥에 바로 돌릴 수도 없다.
         *          읽기 검사가 없는 타입(`hasReadValidator`)은 걷지 않고 빈 결과다.
         */
        [[nodiscard]] static ValidationContext validateRead( const TypeInfo& type, const void* pInstance );
        /**
         * @brief 이 타입(기반 · 값으로 든 구조체 포함)에 검증 함수가 하나라도 있으면 true 입니다. 없으면 `validateObject` 를 부를 까닭이 없다.
         * @details 형식에 묶인 검사(읽기 검사 · 이름 칸)는 `TypeInfo` 의 판정 비트로 본다. 등록 · 해제가 바뀐 타입과 자손만 다시 구한다(`TypeRegistry::relinkAffectedLocked` → `TypeInfo::computeDerivedFlags`).
         *          데이터 검증 등록은 형식 등록 뒤(개발 모듈 적재)에 붙어 비트에 넣지 못하므로 부를 때 사슬과 값 멤버 타입을 내려가며 찾는다. 등록이 없는 구성(배포)은 목록이 비어 바로 끝난다.
         */
        static bool hasValidator( const TypeInfo& type );
        /** @brief 위 판정을 지금 구합니다(캐시하지 않는다). 칸 타입을 재귀로 따라가므로 칸 타입의 상속 목록이 지어져 있어야 한다. 칸 타입은 @p resolver 로 찾는다(레지스트리 잠금 안에서도 부른다). */
        static bool computeHasValidator( const TypeInfo& type, const TypeResolver& resolver );
        /** @brief 읽기 검사(값으로 든 구조체 포함)가 하나라도 있으면 true 입니다(`TypeInfo` 의 판정 비트). */
        static bool hasReadValidator( const TypeInfo& type );
        /** @brief 위 판정을 지금 구합니다(캐시하지 않는다, `computeHasValidator` 와 같은 조건). */
        static bool computeHasReadValidator( const TypeInfo& type, const TypeResolver& resolver );
    };
} // namespace sw
