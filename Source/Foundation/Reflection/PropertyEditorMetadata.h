/**
 * @file PropertyEditorMetadata.h
 * @brief 에디터 · 문서만 읽는 리플렉션 메타데이터(카테고리 · 표시 이름 · 툴팁 · 커스텀 메타 · 편집 조건 · 슬라이더 범위)와 그 옆 표입니다.
 * @details 런타임 메타데이터(`ReflectionMetadata.h`)와 떼어 둔다 — 그 구조체는 이 데이터를 포인터 하나(`_pEditor`)로만 가리켜 배치가 구성마다 같다.
 *          값은 생성기가 헤더마다 내는 개발 전용 단위(`<이름>.gen.meta.cpp`)가 정적 등록으로 올리고(`TypeEditorMetadataSource`), 타입을 등록할 때
 *          `TypeRegistry` 가 FQN 으로 찾아 붙인다(`TypeEditorMetadataRegistry::find`). 배포 구성은 그 단위를 짓지 않아 포인터가 비고, 읽는 쪽은 기본값을 본다.
 *          언리얼 `WITH_METADATA`(UMetaData 를 패키지 옆 표에 두고 배포에서 뺀다)와 같은 자리다 — 다만 `#if` 로 칸을 가르지 않고 빌드 단위로 가른다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Registry/NamedEntryRegistry.h"
#include "Core/String/Name/hashed_string.h"

namespace sw
{
    /** @brief `REFLECT()` 에 적은 에디터 메타데이터입니다. 멤버 이름은 생성기 DTO(`ParsedTypeInfo`)와 같다 — 생성 코드가 이름으로 넣는다. */
    struct SW_API TypeEditorMetadata
    {
        string                               _category;
        string                               _displayName;
        string                               _tooltip;
        unordered_map<hashed_string, string> _mapCustomMeta;
        uint8                                _bHideInMenu   : 1; ///< "Add Component" 메뉴에서 숨긴다
        [[maybe_unused]] uint8               _reservedFlags : 7;

        TypeEditorMetadata() noexcept;

        /** @brief 커스텀 메타데이터를 조회합니다. 없으면 nullptr 입니다. */
        const string* findCustomMeta( const hashed_string& key ) const noexcept;
        /** @brief 아무것도 적지 않은 기본값입니다(배포 구성 · 메타데이터 없는 타입처럼 포인터가 빈 타입이 읽는다). */
        static const TypeEditorMetadata& getDefault() noexcept;
    };

    /** @brief `PROPERTY()` 에 적은 에디터 메타데이터입니다. 이벤트(멀티캐스트 델리게이트 PROPERTY)도 같은 형식의 표시 칸을 쓴다. */
    struct SW_API PropertyEditorMetadata
    {
        string                               _category;
        string                               _displayName;
        string                               _tooltip;
        unordered_map<hashed_string, string> _mapCustomMeta;
        /** @brief `EditCondition = "…"` 에 적은 글입니다(문서 · 덤프). 판정은 생성된 `PropertyMetadata::_pEditCondition` 이 합니다. */
        string _editCondition;
        /** @brief `FileFilter = "*.png;*.dds"` 로 적은, 경로 필드가 받는 파일 형식입니다. */
        string _fileFilter;
        string _watch; ///< `PROPERTY( Watch = "..." )` — 이 이름의 자동화 감시 값(`ReflectedDevEntrySubsystem`)
        /** @brief `UIMin` 과 `UIMax` 로 정한 인스펙터 슬라이더와 드래그 범위입니다. 허용 범위(`PropertyMetadata::_minRange`)와는 별개입니다. */
        float32                _uiMinRange;
        float32                _uiMaxRange;
        uint8                  _bHasUIMinRange      : 1;
        uint8                  _bHasUIMaxRange      : 1;
        uint8                  _bEditConditionHides : 1; ///< 조건이 거짓이면 막지 않고 숨긴다
        uint8                  _bColorHDR           : 1; ///< 색을 HDR 로 편집한다. 1 을 넘는 값을 허용한다
        uint8                  _bMultiline          : 1; ///< 여러 줄 텍스트 필드
        uint8                  _bHideInInspector    : 1; ///< 에디터 인스펙터에서 숨긴다(`HideInInspector`)
        [[maybe_unused]] uint8 _reservedDisplay     : 2;

        PropertyEditorMetadata() noexcept;

        /** @brief 슬라이더 범위(`UIMin`, `UIMax`)가 모두 있으면 true 입니다. */
        bool hasFullUIRange() const noexcept { return _bHasUIMinRange != SW_FALSE && _bHasUIMaxRange != SW_FALSE; }
        /** @brief 커스텀 메타데이터를 조회합니다. 없으면 nullptr 입니다. */
        const string* findCustomMeta( const hashed_string& key ) const noexcept;
        /** @brief 아무것도 적지 않은 기본값입니다. */
        static const PropertyEditorMetadata& getDefault() noexcept;
    };

    /** @brief `FUNCTION()` 에 적은 에디터 메타데이터입니다. */
    struct SW_API FunctionEditorMetadata
    {
        string                               _category;
        string                               _displayName;
        string                               _tooltip;
        string                               _editorPreview; ///< `FUNCTION( EditorPreview = "..." )` 의 값이다. 에디터 뷰포트 미리보기가 이 값으로 메서드를 찾는다
        string                               _devCommand;    ///< `FUNCTION( DevCommand = "..." )` — 이 이름의 개발 명령(`ReflectedDevEntrySubsystem`)
        string                               _watch;         ///< `FUNCTION( Watch = "..." )` — 이 이름의 자동화 감시 값(`ReflectedDevEntrySubsystem`)
        unordered_map<hashed_string, string> _mapCustomMeta;
        uint8                                _bCallInEditor : 1; ///< 에디터 인스펙터에 실행 버튼을 보여 준다
        uint8                                _bExec         : 1; ///< 콘솔 명령 `exec` 로 부를 수 있다(`ExecFunctionCommand`)
        uint8                                _bWallClock    : 1; ///< `FUNCTION( Watch, Clock = Wall )` — 감시 값이 바깥 일을 따라 바뀐다(벽시계 감시 값)
        [[maybe_unused]] uint8               _reserved      : 5;

        FunctionEditorMetadata() noexcept;

        /** @brief 커스텀 메타데이터를 조회합니다. 없으면 nullptr 입니다. */
        const string* findCustomMeta( const hashed_string& key ) const noexcept;
        /** @brief 아무것도 적지 않은 기본값입니다. */
        static const FunctionEditorMetadata& getDefault() noexcept;
    };

    /** @brief 열거자 하나 뒤에 적은 `ENUMERATOR( … )` 의 에디터 메타데이터입니다(언리얼 `UMETA` — DisplayName · ToolTip · Hidden). 멤버 이름은 생성기 DTO(`ParsedEnumeratorInfo`)와 같다. */
    struct SW_API EnumeratorEditorMetadata
    {
        string                               _displayName; ///< 현지화 원문이다. 그릴 글은 `LocalizedText::findEnum` 이 표에서 찾는다
        string                               _tooltip;
        hashed_string                        _color; ///< 테마 색 토큰 이름(`Signal.Error`). 그릴 때 해시로 찾으므로 해시 이름으로 든다
        string                               _unit;  ///< 값 옆에 붙는 단위 글(`B/s`)
        unordered_map<hashed_string, string> _mapCustomMeta;
        uint8                                _bHidden       : 1; ///< 에디터 선택지에서 숨긴다. 값은 그대로 읽고 쓴다
        [[maybe_unused]] uint8               _reservedFlags : 7;

        EnumeratorEditorMetadata() noexcept;

        /** @brief 커스텀 메타데이터를 조회합니다. 없으면 nullptr 입니다. */
        const string* findCustomMeta( const hashed_string& key ) const noexcept;
        /** @brief 아무것도 적지 않은 기본값입니다(메타데이터 없는 열거자 · 배포 구성). */
        static const EnumeratorEditorMetadata& getDefault() noexcept;
    };

    /** @brief `ENUM()` 에 적은 에디터 메타데이터(커스텀 메타)와 열거자마다의 표시 메타입니다. */
    struct SW_API EnumEditorMetadata
    {
        unordered_map<hashed_string, string>                   _mapCustomMeta;
        unordered_map<hashed_string, EnumeratorEditorMetadata> _mapEnumerator; ///< 열거자 이름 → `ENUMERATOR( … )`. 적은 열거자만 있다

        /** @brief 커스텀 메타데이터를 조회합니다. 없으면 nullptr 입니다. */
        const string* findCustomMeta( const hashed_string& key ) const noexcept;
        /** @brief 생성 코드가 열거자 줄을 채울 칸입니다. */
        EnumeratorEditorMetadata& addEnumerator( const hashed_string& name ) { return _mapEnumerator[name]; }
        /** @brief 열거자의 표시 메타입니다. 적지 않았으면 기본값입니다. */
        const EnumeratorEditorMetadata& findEnumerator( const hashed_string& name ) const noexcept;
    };
} // namespace sw

namespace sw
{
    /** @brief 에디터 메타데이터 줄이 붙는 대상입니다. */
    enum class EditorMetadataTarget : uint8
    {
        Type,
        Property,
        Event,
        Function,
        Enum,
        Enumerator,
    };

    /** @brief 에디터 메타데이터 줄의 칸입니다. 이름은 멤버 `_x` · `_bX` 의 X 다 — 생성기가 표(`PredefinedAnnotationField.xxx`)의 멤버 이름으로 짓는다. */
    enum class EditorMetadataField : uint8
    {
        Category,
        DisplayName,
        Tooltip,
        CustomMeta, ///< 글이 값이고 열쇠 칸이 키다
        EditCondition,
        FileFilter,
        EditorPreview,
        HideInMenu,
        HideInInspector,
        EditConditionHides,
        ColorHDR,
        Multiline,
        CallInEditor,
        Exec,
        DevCommand,
        Watch,
        Clock, ///< 글 칸이지만 `Wall` 하나만 오고 `FunctionEditorMetadata::_bWallClock` 을 켠다
        Hidden,
        Color,
        Unit,
        UIMinRange, ///< 숫자 칸
        UIMaxRange, ///< 숫자 칸
    };

    /**
     * @brief 개발 전용 생성 단위(`<이름>.gen.meta.cpp`)의 상수 줄 하나입니다 — 대상 하나의 칸 하나(언리얼 UHT 가 메타데이터를 `FMetaDataPairParam` 표로 넘기는 자리).
     * @details 채우는 코드를 대상마다 내지 않는다. 엔진의 한 곳(`TypeEditorMetadataSource::fill`)이 줄을 돌며 넣는다. 그 대상에 없는 칸이면 멈춘다(생성기와 엔진이 어긋났다).
     */
    struct EditorMetadataRow
    {
        EditorMetadataTarget _target;
        EditorMetadataField  _field;
        const utf8*          _pName{};          ///< 프로퍼티 · 이벤트 이름, 메서드의 찾는 이름, 열거자 이름. 타입 · 열거형 자신이면 nullptr
        const utf8*          _pText{ nullptr }; ///< 글 칸의 글(플래그 칸이면 nullptr — 줄이 있으면 켠다)
        const utf8*          _pKey{ nullptr };  ///< 커스텀 메타의 키
        float32              _number{ 0.0f };   ///< 숫자 칸의 값
    };
} // namespace sw

namespace sw
{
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
     * @struct TypeEditorMetadataSource
     * @brief 개발 전용 생성 단위 하나가 올리는 타입 줄입니다(그 단위의 정적 저장소에 있다). 줄 목록(정적 등록)은 이 형식의 static 멤버가 다룬다.
     * @details 타입을 등록하는 `TypeRegistry` 가 FQN 으로 찾아 묶음을 만든다. 배포 구성은 생성 단위를 짓지 않아 목록이 비어 있다.
     */
    struct SW_API TypeEditorMetadataSource
    {
        static constexpr const utf8* kEntryKind = "Type editor metadata";

        const utf8*              _pFqn; ///< 타입 FQN(`TypeInfo::_fullyQualifiedName`)
        const EditorMetadataRow* _pRow;
        uint32                   _rowCount;

        /** @brief 줄들을 묶음에 넣습니다. */
        void fill( TypeEditorMetadataSet& outSet ) const;

        const utf8* getEntryName() const { return _pFqn; }
        /** @brief FQN 을 이름으로 든 줄 목록입니다. 함수 정적이라 다른 TU · DLL 의 정적 등록자가 먼저 와도 비어 있는 채로 선다. 같은 FQN 은 거절한다(핫 리로드의 교체 이미지는 대체한다). */
        static RegistrationList<const TypeEditorMetadataSource>& getEntries();
    };

    /** @struct EnumEditorMetadataSource @brief 개발 전용 생성 단위 하나가 올리는 열거형 줄입니다(`TypeEditorMetadataSource` 의 짝). */
    struct SW_API EnumEditorMetadataSource
    {
        static constexpr const utf8* kEntryKind = "Enum editor metadata";

        const utf8*              _pFqn;
        const EditorMetadataRow* _pRow;
        uint32                   _rowCount;

        /** @brief 줄들을 열거형 묶음에 넣습니다. */
        void fill( EnumEditorMetadata& outMetadata ) const;

        const utf8*                                              getEntryName() const { return _pFqn; }
        static RegistrationList<const EnumEditorMetadataSource>& getEntries();
    };

    /** @brief 타입 줄 표입니다. `find` 는 FQN 의 줄이고, 없으면(배포 · 메타데이터 없는 타입) nullptr 입니다. */
    using TypeEditorMetadataRegistry = NamedEntryRegistry<TypeEditorMetadataSource>;
    /** @brief 열거형 줄 표입니다. */
    using EnumEditorMetadataRegistry = NamedEntryRegistry<EnumEditorMetadataSource>;

    /** @brief 생성 단위가 두는 타입 줄 정적 등록자입니다(모듈이 내려가면 뺀다). */
    SW_DEFINE_NAMED_ENTRY_REGISTRAR( TypeEditorMetadataRegistrar, TypeEditorMetadataSource );
    /** @brief 생성 단위가 두는 열거형 줄 정적 등록자입니다. */
    SW_DEFINE_NAMED_ENTRY_REGISTRAR( EnumEditorMetadataRegistrar, EnumEditorMetadataSource );
} // namespace sw
