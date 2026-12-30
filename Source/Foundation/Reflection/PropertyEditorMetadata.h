/**
 * @file PropertyEditorMetadata.h
 * @brief 에디터 · 문서만 읽는 리플렉션 메타데이터(카테고리 · 표시 이름 · 툴팁 · 커스텀 메타 · 편집 조건 · 슬라이더 범위)와 그 옆 표입니다.
 * @details 런타임 메타데이터(`PropertyMetadata.h`)와 떼어 둔다 — 그 구조체는 이 데이터를 포인터 하나(`_pEditor`)로만 가리켜 배치가 구성마다 같다.
 *          칸은 애노테이션 키 표(`PredefinedAnnotationField.xxx`)의 Display · Editor 줄이 만든다. 줄 표의 칸 이름과 줄을 넣는 코드도 같은 줄에서 나온다.
 *          값은 생성기가 헤더마다 내는 개발 전용 단위(`<이름>.gen.meta.cpp`)가 정적 등록으로 올리고(`TypeEditorMetadataSource`), 타입을 등록할 때
 *          `TypeRegistry` 가 정규 이름으로 찾아 붙인다(`TypeEditorMetadataRegistry::find`). 배포 구성은 그 단위를 짓지 않아 포인터가 비고, 읽는 쪽은 기본값을 본다.
 *          언리얼 `WITH_METADATA`(UMetaData 를 패키지 옆 표에 두고 배포에서 뺀다)와 같은 자리다 — 다만 `#if` 로 칸을 가르지 않고 빌드 단위로 가른다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Registry/NamedEntryRegistry.h"
#include "Core/String/Name/hashed_string.h"

namespace sw
{
    /** @brief 커스텀 메타 표입니다(언리얼 `UMetaData` 의 키 → 값 맵). 어느 대상이든 `Meta = "Key=Value"` 로 적은 것을 같은 맵 · 같은 조회로 읽는다. */
    struct SW_API EditorCustomMeta
    {
        unordered_map<hashed_string, string> _mapValue;

        /** @brief 커스텀 메타데이터를 조회합니다. 없으면 nullptr 입니다. */
        const string* find( const hashed_string& key ) const noexcept;
    };

    /** @brief 표의 Type 칸이 에디터 메타데이터에서 갖는 형식입니다. 이름이 표의 낱말이라, 여기 없는 종류를 Display · Editor 로 적으면 컴파일이 멈춘다. */
    struct EditorFieldType
    {
        /** @brief 인스펙터가 칸을 반사 칸으로 그리는지입니다(`PROPERTY( Inspector = … )`). 열거자 이름이 그 키의 낱말이다. */
        enum class InspectorMode : uint8
        {
            Default, ///< 적지 않았다. 반사 칸으로 그린다
            Hidden,  ///< 늘 숨긴다
            Custom,  ///< 인스펙터 확장이 그리는 칸이라 확장이 그려질 때만 반사 칸에서 뺀다
        };

        using Flag         = bool;
        using Text         = string;
        using Name         = hashed_string;    ///< 그리거나 찾을 때 해시로 견주는 이름(테마 색 토큰)
        using OptionalText = optional<string>; ///< 값이 있으면 키를 적은 것이다. 단독으로 적었으면 빈 글이다
        using Number       = optional<float32>;
        using CustomMeta   = EditorCustomMeta;
    };

#define SW_EDITOR_MEMBER_Display( Type, Member ) EditorFieldType::Type Member{};
#define SW_EDITOR_MEMBER_Editor( Type, Member )  EditorFieldType::Type Member{};
#define SW_EDITOR_MEMBER_Runtime( Type, Member )
#define SW_EDITOR_MEMBER_Manual( Type, Member )

    /** @brief `REFLECT()` 에 적은 에디터 메타데이터입니다. 범주를 적지 않으면 기본 범주다. */
    struct SW_API TypeEditorMetadata
    {
#define REGISTER_REFLECT_FIELD( Key, Type, Member, Emit ) SW_EDITOR_MEMBER_##Emit( Type, Member )
#include "Core/ReflectionSchema/PredefinedAnnotationField.xxx"

        TypeEditorMetadata() noexcept;

        /** @brief 아무것도 적지 않은 기본값입니다(배포 구성 · 메타데이터 없는 타입처럼 포인터가 빈 타입이 읽는다). */
        static const TypeEditorMetadata& getDefault() noexcept;
    };

    /**
     * @brief `PROPERTY()` 에 적은 에디터 메타데이터입니다. 이벤트(멀티캐스트 델리게이트 PROPERTY)도 같은 형식의 표시 칸을 쓴다. 범주를 적지 않으면 기본 범주다.
     * @details `_editCondition` · `_visibleCondition` 은 글일 뿐이다(문서 · 덤프). 판정은 생성된 `PropertyMetadata::_pEditCondition` 이 하고, `_visibleCondition` 이 있으면 거짓일 때 막지 않고 숨긴다.
     *          슬라이더 범위(`_uiMinRange` · `_uiMaxRange`)는 허용 범위(`PropertyMetadata::_minRange`)와 별개다.
     */
    struct SW_API PropertyEditorMetadata
    {
        using InspectorMode = EditorFieldType::InspectorMode;

#define REGISTER_PROPERTY_FIELD( Key, Type, Member, Emit ) SW_EDITOR_MEMBER_##Emit( Type, Member )
#include "Core/ReflectionSchema/PredefinedAnnotationField.xxx"

        PropertyEditorMetadata() noexcept;

        /** @brief 슬라이더 범위(`UIMin`, `UIMax`)가 모두 있으면 true 입니다. */
        bool hasFullUIRange() const noexcept { return _uiMinRange.has_value() && _uiMaxRange.has_value(); }
        /** @brief 아무것도 적지 않은 기본값입니다. */
        static const PropertyEditorMetadata& getDefault() noexcept;
    };

    /** @brief `FUNCTION()` 에 적은 에디터 메타데이터입니다. 범주를 적지 않으면 기본 범주다. 개발 명령 · 감시 값은 `ReflectedDevEntrySubsystem` 이 읽는다. */
    struct SW_API FunctionEditorMetadata
    {
#define REGISTER_FUNCTION_FIELD( Key, Type, Member, Emit ) SW_EDITOR_MEMBER_##Emit( Type, Member )
#include "Core/ReflectionSchema/PredefinedAnnotationField.xxx"

        FunctionEditorMetadata() noexcept;

        /** @brief 아무것도 적지 않은 기본값입니다. */
        static const FunctionEditorMetadata& getDefault() noexcept;
    };

    /** @brief 열거자 하나 뒤에 적은 `ENUMERATOR( … )` 의 에디터 메타데이터입니다(언리얼 `UMETA` — DisplayName · ToolTip · Hidden). */
    struct SW_API EnumeratorEditorMetadata // _displayName 은 현지화 원문이다. 그릴 글은 `LocalizedText::findEnum` 이 표에서 찾는다
    {
#define REGISTER_ENUMERATOR_FIELD( Key, Type, Member, Emit ) SW_EDITOR_MEMBER_##Emit( Type, Member )
#include "Core/ReflectionSchema/PredefinedAnnotationField.xxx"

        /** @brief 아무것도 적지 않은 기본값입니다(메타데이터 없는 열거자 · 배포 구성). */
        static const EnumeratorEditorMetadata& getDefault() noexcept;
    };

    /** @brief `ENUM()` 에 적은 에디터 메타데이터(커스텀 메타)와 열거자마다의 표시 메타입니다. */
    struct SW_API EnumEditorMetadata
    {
#define REGISTER_ENUM_FIELD( Key, Type, Member, Emit ) SW_EDITOR_MEMBER_##Emit( Type, Member )
#include "Core/ReflectionSchema/PredefinedAnnotationField.xxx"

        unordered_map<hashed_string, EnumeratorEditorMetadata> _mapEnumerator; ///< 열거자 이름 → `ENUMERATOR( … )`. 적은 열거자만 있다

        /** @brief 생성 코드가 열거자 줄을 채울 칸입니다. */
        EnumeratorEditorMetadata& addEnumerator( const hashed_string& name ) { return _mapEnumerator[name]; }
        /** @brief 열거자의 표시 메타입니다. 적지 않았으면 기본값입니다. */
        const EnumeratorEditorMetadata& findEnumerator( const hashed_string& name ) const noexcept;
    };

#undef SW_EDITOR_MEMBER_Display
#undef SW_EDITOR_MEMBER_Editor
#undef SW_EDITOR_MEMBER_Runtime
#undef SW_EDITOR_MEMBER_Manual

    /**
     * @struct TypeEditorMetadataSet
     * @brief 타입 하나의 에디터 메타데이터 묶음입니다 — 타입 줄, 프로퍼티 · 이벤트(이름), 메서드(찾는 이름 `FunctionInfo::_hashName`).
     * @details 개발 전용 생성 단위의 줄 표에서 채우고(`TypeEditorMetadataSource::fill`) `TypeRegistry` 가 든다. 맵은 노드 기반이라 다 채운 뒤에는 원소 주소가 바뀌지 않는다 — 리플렉션 정보가 그 주소를 가리킨다.
     */
    struct SW_API TypeEditorMetadataSet
    {
        TypeEditorMetadata                                   _type;
        unordered_map<hashed_string, PropertyEditorMetadata> _mapProperty;
        unordered_map<hashed_string, PropertyEditorMetadata> _mapEvent;
        unordered_map<hashed_string, FunctionEditorMetadata> _mapFunction;

        PropertyEditorMetadata& addProperty( const hashed_string& name ) { return _mapProperty[name]; }
        PropertyEditorMetadata& addEvent( const hashed_string& name ) { return _mapEvent[name]; }
        FunctionEditorMetadata& addFunction( const hashed_string& lookupName ) { return _mapFunction[lookupName]; }
    };

    /**
     * @brief 생성 단위 하나가 올리는 줄 표(타입 · 열거형 공통)입니다. 생성 코드가 `{ { 정규 이름, 줄, 개수 } }` 로 채운다.
     * @details 타입 · 열거형 줄은 채우는 대상(`fill`)과 등록 목록만 다르다. 등록 목록은 형식마다 따로라 그 둘은 파생이 든다.
     */
    struct SW_API EditorMetadataRowTable
    {
        /**
         * @brief 개발 전용 생성 단위(`<이름>.gen.meta.cpp`)의 상수 줄 하나입니다 — 대상 하나의 칸 하나(언리얼 UHT 가 메타데이터를 `FMetaDataPairParam` 표로 넘기는 자리).
         * @details 채우는 코드를 대상마다 내지 않는다. 엔진의 한 곳(`TypeEditorMetadataSource::fill`)이 줄을 돌며 넣는다. 그 대상에 없는 칸이면 멈춘다(생성기와 엔진이 어긋났다).
         */
        struct Row
        {
            /** @brief 에디터 메타데이터 줄이 붙는 대상입니다. */
            enum class Target : uint8
            {
                Type,
                Property,
                Event,
                Function,
                Enum,
                Enumerator,
            };

            // 줄의 칸 — 스코프마다 표의 키 철자 그대로다. 줄에 실리는 것은 Display · Editor 키뿐이고, 나머지 키의 줄은 `fill` 이 멈춘다.
            /** @brief `Target::Type` 줄의 칸입니다. */
            enum class ReflectField : uint8
            {
#define REGISTER_REFLECT_FIELD( Key, Type, Member, Emit ) Key,
#include "Core/ReflectionSchema/PredefinedAnnotationField.xxx"
            };
            /** @brief `Target::Property` · `Target::Event` 줄의 칸입니다. */
            enum class PropertyField : uint8
            {
#define REGISTER_PROPERTY_FIELD( Key, Type, Member, Emit ) Key,
#include "Core/ReflectionSchema/PredefinedAnnotationField.xxx"
            };
            /** @brief `Target::Function` 줄의 칸입니다. */
            enum class FunctionField : uint8
            {
#define REGISTER_FUNCTION_FIELD( Key, Type, Member, Emit ) Key,
#include "Core/ReflectionSchema/PredefinedAnnotationField.xxx"
            };
            /** @brief `Target::Enum` 줄의 칸입니다. */
            enum class EnumField : uint8
            {
#define REGISTER_ENUM_FIELD( Key, Type, Member, Emit ) Key,
#include "Core/ReflectionSchema/PredefinedAnnotationField.xxx"
            };
            /** @brief `Target::Enumerator` 줄의 칸입니다. */
            enum class EnumeratorField : uint8
            {
#define REGISTER_ENUMERATOR_FIELD( Key, Type, Member, Emit ) Key,
#include "Core/ReflectionSchema/PredefinedAnnotationField.xxx"
            };

            Target      _target;
            uint8       _field;  ///< 대상의 칸 열거(`ReflectField` · `PropertyField` …)의 값
            float32     _number; ///< 숫자 칸의 값
            const utf8* _pName;  ///< 프로퍼티 · 이벤트 이름, 메서드의 찾는 이름, 열거자 이름. 타입 · 열거형 자신이면 nullptr
            const utf8* _pText;  ///< 글 칸의 글(깃발 · 숫자 칸이면 nullptr — 깃발은 줄이 있으면 켠다)
            const utf8* _pKey;   ///< 커스텀 메타의 키

            template <typename TField>
            constexpr Row( const Target target, const TField field, const utf8* pName, const utf8* pText = nullptr, const utf8* pKey = nullptr, const float32 number = 0.0f ) noexcept
                : _target{ target }
                , _field{ static_cast<uint8>( field ) }
                , _number{ number }
                , _pName{ pName }
                , _pText{ pText }
                , _pKey{ pKey }
            {
            }
        };

        const utf8* _pFullyQualifiedName; ///< 타입 · 열거형 정규 이름(`TypeInfo::_fullyQualifiedName`)
        const Row*  _pRow;
        uint32      _rowCount;

        const utf8* getEntryName() const { return _pFullyQualifiedName; }
    };

    /**
     * @struct TypeEditorMetadataSource
     * @brief 개발 전용 생성 단위 하나가 올리는 타입 줄입니다(그 단위의 정적 저장소에 있다). 줄 목록(정적 등록)은 이 형식의 static 멤버가 다룬다.
     * @details 타입을 등록하는 `TypeRegistry` 가 정규 이름으로 찾아 묶음을 만든다. 배포 구성은 생성 단위를 짓지 않아 목록이 비어 있다.
     */
    struct SW_API TypeEditorMetadataSource : EditorMetadataRowTable
    {
        static constexpr const utf8* kEntryType = "Type editor metadata";

        /** @brief 줄들을 묶음에 넣습니다. */
        void fill( TypeEditorMetadataSet& outSet ) const;

        /** @brief 정규 이름을 이름으로 든 줄 목록입니다. 함수 정적이라 다른 TU · DLL 의 정적 등록자가 먼저 와도 비어 있는 채로 선다. 같은 정규 이름은 거절한다(핫 리로드의 교체 이미지는 대체한다). */
        static RegistrationList<const TypeEditorMetadataSource>& getEntries();
    };

    /** @struct EnumEditorMetadataSource @brief 개발 전용 생성 단위 하나가 올리는 열거형 줄입니다(`TypeEditorMetadataSource` 의 짝). */
    struct SW_API EnumEditorMetadataSource : EditorMetadataRowTable
    {
        static constexpr const utf8* kEntryType = "Enum editor metadata";

        /** @brief 줄들을 열거형 묶음에 넣습니다. */
        void fill( EnumEditorMetadata& outMetadata ) const;

        static RegistrationList<const EnumEditorMetadataSource>& getEntries();
    };

    /** @brief 타입 줄 표입니다. `find` 는 정규 이름의 줄이고, 없으면(배포 · 메타데이터 없는 타입) nullptr 입니다. */
    using TypeEditorMetadataRegistry = NamedEntryRegistry<TypeEditorMetadataSource>;
    /** @brief 열거형 줄 표입니다. */
    using EnumEditorMetadataRegistry = NamedEntryRegistry<EnumEditorMetadataSource>;

    /** @brief 생성 단위가 두는 타입 줄 정적 등록자입니다(모듈이 내려가면 뺀다). */
    SW_DEFINE_NAMED_ENTRY_AUTO_REGISTER( TypeEditorMetadataAutoRegister, TypeEditorMetadataSource );
    /** @brief 생성 단위가 두는 열거형 줄 정적 등록자입니다. */
    SW_DEFINE_NAMED_ENTRY_AUTO_REGISTER( EnumEditorMetadataAutoRegister, EnumEditorMetadataSource );
} // namespace sw
