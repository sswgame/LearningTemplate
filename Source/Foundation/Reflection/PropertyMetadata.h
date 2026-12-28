/**
 * @file PropertyMetadata.h
 * @brief `REFLECT()` · `PROPERTY()` · `FUNCTION()` 에 적은 런타임 메타데이터(속성 키 표)입니다. 기본값, 범위, 직렬화 · 복제 · 세이브 플래그를 담습니다.
 * @details 속성 키를 더할 때마다 바뀌는 구조라 `TypeInfo.h` 에서 갈랐습니다. `TypeInfo.h` 는
 *          `ReflectMetadataBox` 로 이 구조를 값처럼 들 뿐 정의를 모르므로, `GameObject.h` · `Component.h` 를 거쳐 그 헤더를 읽는 TU 는
 *          이 파일이 바뀌어도 다시 컴파일되지 않습니다. 메타데이터 칸(`info._metadata->hasFlag( … )` 등)을 읽거나 쓰는 TU 만 이 파일을 include 합니다.
 *          생성 코드(.gen.cpp)는 `Engine/World/Object/GeneratedCodeIncludes.h` 가 include 합니다.
 *          에디터 · 문서만 읽는 칸(카테고리 · 툴팁 · 커스텀 메타 · 편집 조건 · 슬라이더 범위)은 옆 표(`PropertyEditorMetadata.h`)에 있고 여기서는 포인터(`_pEditor`)로만
 *          가리킨다 — 그래서 이 구조체들의 배치는 구성(개발 · 배포)마다 같다(언리얼 `WITH_METADATA` 는 같은 칸을 `#if` 로 가른다).
 */
#pragma once
#include "Core/CoreFwd.h"
#include "Core/Math/PackedValues.h"

#include "Foundation/Reflection/ReflectMetadataBox.h"

namespace sw
{
    enum class ReflectUnitType : uint8; // `ReflectUnit.h` — 칸만 든다(표 · 변환은 읽는 쪽이 include 한다)
    struct FunctionEditorMetadata;
    struct PropertyEditorMetadata;
    struct TypeEditorMetadata;

    /// @brief `REFLECT()` 를 붙인 클래스와 구조체의 메타데이터입니다. 에디터 메타데이터와 저장 판을 담습니다(재정의 특성은 `TypeInfo::_flags` 의 `TypeDescFlag` 비트).
    struct SW_API TypeMetadata
    {
        /** @brief 에디터 메타데이터(`PropertyEditorMetadata.h`)입니다. 타입을 등록할 때 `TypeRegistry` 가 붙이고, 없으면(배포 · 적은 것 없음) nullptr 입니다. 읽기는 `getEditor` 로. */
        const TypeEditorMetadata* _pEditor;
        /**
         * @brief `REFLECT( Version = N )` 의 저장 판입니다. 적지 않으면 첫 판(0)이다.
         * @details 판은 타입 한 곳에 둔다(ezEngine 의 타입 판 · 언리얼 `FCustomVersion` 자리). 이 타입을 싣는 그릇(상태 바이트 · 서비스 레코드)은 그릇마다 판을 따로 두지 않고
         *          이 값을 머리에 싣고, 옛 판은 이 타입에 등록한 패치 사슬(`SW_TYPE_VERSION_PATCH`)이 올린다.
         */
        uint32 _version;

        TypeMetadata() noexcept;

        /** @brief 타입의 저장 판입니다. `REFLECT( Version )` 를 적지 않았으면 첫 판(0)입니다. */
        uint32 getVersion() const noexcept { return _version; }

        /** @brief 에디터 메타데이터입니다. 붙지 않았으면 기본값(`TypeEditorMetadata::getDefault`)입니다. */
        const TypeEditorMetadata& getEditor() const noexcept;
    };

    /**
     * @brief 한 객체에서 푼 프로퍼티의 허용 범위(`PROPERTY( Min · Max )`)입니다. 적은 쪽 경계만 막습니다(`PropertyMetadata::computeAllowedRange`).
     * @details 경계는 float64 다. 필드 경계는 float64 로 읽히고, 숫자 경계(float32 로 보관)는 넓혀 담는다.
     */
    struct PropertyAllowedRange
    {
        float64 _min{ 0.0 };
        float64 _max{ 0.0 };
        bool    _bHasMin{ false };
        bool    _bHasMax{ false };

        /** @brief @p value 가 적힌 경계 안이면 true 입니다. 경계가 없으면 늘 true 입니다. 경계를 하나라도 적은 칸은 NaN 을 받지 않는다(NaN 은 어느 비교에도 거짓이다). */
        bool contains( const float64 value ) const noexcept
        {
            const bool bBelow = _bHasMin && ( value >= _min ) == false;
            const bool bAbove = _bHasMax && ( value <= _max ) == false;
            return bBelow == false && bAbove == false;
        }
    };

    /**
     * @brief 런타임 프로퍼티 메타데이터의 플래그 비트입니다(`PropertyMetadata::_flags` · `PropertyMetadataDesc::_flags`).
     * @details 이름은 생성기 표(`PredefinedAnnotationField.xxx`)의 멤버 `_b<X>` 의 X 다 — 생성기가 그 이름으로 `PropertyMetadataFlag::k<X>` 를 낸다.
     */
    struct PropertyMetadataFlag
    {
        /**
         * @brief 아래 경계와 위 경계를 각각 적었는지입니다(`PROPERTY( Min = … )`, `Max = …`). 적은 쪽만 막습니다.
         * @details 경계 표시를 하나로 합치면 `Min = 0` 만 적은 프로퍼티의 위 경계가 기본값 1 로 남아, 인스펙터가 그 값을 1 에서 막는다.
         *          슬라이더는 두 경계가 모두 있을 때만 그린다(`PropertyEditorMetadata::hasFullUIRange`).
         */
        static constexpr uint32 kHasMinRange = 1u << 0;
        static constexpr uint32 kHasMaxRange = 1u << 1;
        static constexpr uint32 kReadOnly    = 1u << 2;
        /** @brief 부모 엘리먼트의 XML attribute 로 직렬화합니다(`PROPERTY( XMLAttribute )`). */
        static constexpr uint32 kXMLAttribute = 1u << 3;
        static constexpr uint32 kAssetPath    = 1u << 4;
        /** @brief 직렬화(JSON, XML, 바이너리, Diff)의 저장과 로드 대상에서 뺍니다(`Transient`, `NonSerialized`). */
        static constexpr uint32 kTransient = 1u << 5;
        /**
         * @brief 값이 비어 있으면 쓸 때 생략합니다(`PROPERTY( SkipIfEmpty )`).
         * @details 리플렉션 직렬화는 기본적으로 모든 PROPERTY 를 쓴다. 그래야 "파일에 없음"과 "명시적으로 비어 있음"을 구분할 수 있기 때문이다.
         *          그런데 선택적 필드(쓰지 않는 셰이더 스테이지의 진입점 같은 것)까지 모두 쓰면 파일을 읽기 어려워진다.
         *          이 플래그를 쓰면 스키마가 생략 여부를 직접 선언한다. 생략해도 된다고 선언한 필드만 생략하므로 모호함이 생기지 않는다.
         * @note 읽기에는 영향이 없다. 파일에 없으면 멤버 초기값이 그대로 남는다.
         */
        static constexpr uint32 kSkipIfEmpty = 1u << 6;
        /** @brief 네트워크 복제 대상입니다(`Replicated`, `RepNotify`). 네트워크 계층이 `PropertyRoleUtil::collectReplicatedProperties` 로 모읍니다. */
        static constexpr uint32 kReplicated = 1u << 7;
        /**
         * @brief 데이터 파일이 반드시 적어야 하는 칸입니다(`PROPERTY( Required )`). 빠지면 엄격한 읽기(`XMLFields::readProperties`)가 이름과 함께 오류를 냅니다.
         * @details 초기값은 형식일 뿐 기본값이 아니라는 표시다. 표시가 없는 칸은 초기값이 스키마 기본값이다.
         */
        static constexpr uint32 kRequired = 1u << 8;
        /**
         * @brief 이 칸이 목록 원소의 열쇠입니다(`PROPERTY( InheritKey )`). 부모를 가리키는 데이터(`_base`)가 이 원소의 목록을 이 칸의 값으로 합칩니다(`DataInheritance`).
         * @details 열쇠가 없는 목록은 합치지 않고 자식이 적으면 통째로 바뀝니다. 언리얼은 배열 원소에 열쇠가 없어 통째로 델타를 쓰고, 유니티는 인덱스로 짚어 끼워 넣으면 어긋납니다 — 이름으로 짚으면 둘 다 없습니다.
         */
        static constexpr uint32 kInheritKey = 1u << 9;
        /**
         * @brief 세이브 대상입니다(`SaveGame`).
         * @details 타입(기반 포함)에 `SaveGame` 프로퍼티가 하나라도 있으면 세이브 직렬화(`SerializePurpose::SaveGame`)는 그 프로퍼티만 쓴다.
         *          하나도 없는 타입은 모든 프로퍼티를 쓴다(`TypeInfo::hasSaveGameProperty`).
         */
        static constexpr uint32 kSaveGame = 1u << 10;
        /** @brief 시퀀서 값 트랙이 섞을 수 있는 프로퍼티입니다(`Interp`). 숫자, float2, float3, float4, quaternion 만 허용하며 파서가 나머지를 막습니다. */
        static constexpr uint32 kInterp = 1u << 11;
        /**
         * @brief 플레이 중에만 의미가 있는 상태입니다(`RuntimeState`). 저작 저장(`SerializePurpose::Authoring`)은 쓰지 않고, 스냅샷과 세이브는 씁니다.
         * @details 판정 표는 `PropertySerializer::shouldSerializeProperty` 한 곳이다. 저작 파일을 읽을 때 이 칸이 있으면 로드 오류다(옛 데이터를 다시 쓴다).
         *          `Transient` · `Required` 와 함께 붙이면 파서가 멈춘다.
         */
        static constexpr uint32 kRuntimeState = 1u << 12;
        /**
         * @brief 부모가 없는 원소만 반드시 적는 칸입니다(`PROPERTY( RequiredAtRoot )`). 부모를 가리키는 칸(`kInheritParent`)이 적힌 원소는 물려받은 값을 쓴다.
         * @details 판정은 `PropertyConstraints::isRequiredValueMissing` 한 곳이다 — 손 읽기가 "부모가 없으면 이 칸 필수" 를 따로 적지 않는다(문화권 표의 `digits`).
         */
        static constexpr uint32 kRequiredAtRoot = 1u << 13;
        /** @brief 이 칸이 같은 표의 부모 원소를 가리킵니다(`PROPERTY( InheritParent )`). 비어 있지 않게 적히면 그 원소는 상속한다. */
        static constexpr uint32 kInheritParent = 1u << 14;
        /**
         * @brief 바깥 문서(`JSONFields::readExternal` · `overlayExternal`)가 글 칸에 정수를, 수 칸에 숫자 글을 적어도 받습니다(`PROPERTY( LooseNumber )`).
         * @details 바깥 문서는 칸 형식과 JSON 형식이 맞아야 읽는다(글 칸은 글, 정수 칸은 정수, 불리언 칸은 true · false). 같은 키를 숫자로도 글로도 보내는 공급자(스팀 주문 번호 · 구글 int64)만 그 칸에 단다.
         *          설정 파일 읽기(`readProperties`)는 이 표시와 상관없다.
         */
        static constexpr uint32 kLooseNumber = 1u << 15;
        /** @brief 선언하지 않은 이름의 속성 · 키를 모두 받는 목록 칸입니다(`PROPERTY( ExtraAttributes )`). 원소 구조체의 첫 칸이 이름, 둘째 칸이 값이다(`XMLFields::readProperties` · `JSONFields`). */
        static constexpr uint32 kExtraAttributes = 1u << 16;
        /**
         * @brief XML 에서 자식 원소로 적는 칸입니다(`PROPERTY( ChildElement )`). 구조체는 원소 하나, 목록은 감싼 원소 안의 줄(`PropertyMetadata::_itemElement`)이다.
         * @details 표시가 없는 칸은 속성 하나다. JSON · 바이너리는 이 표시와 상관없이 값 그대로 싣는다.
         */
        static constexpr uint32 kChildElement = 1u << 17;
        /** @brief XML 에서 부모 바로 아래 되풀이하는 자식 원소의 목록입니다(`PROPERTY( RepeatedElement )`). 원소 이름은 칸 이름이다. */
        static constexpr uint32 kRepeatedElement = 1u << 18;
        /** @brief 적었으면 원소가 하나 이상이어야 하는 목록입니다(`PROPERTY( NonEmpty )`). 글 형식의 칸 읽기(`XMLFields` · `JSONFields`)가 본다. */
        static constexpr uint32 kNonEmpty = 1u << 19;
        /**
         * @brief XML 원소의 본문 글이 값인 칸입니다(`PROPERTY( ElementText )`, `<layer name="cost">1 2 3</layer>`). 형식마다 하나다.
         * @details 빈 본문은 적지 않은 것이다. 목록 칸은 속성 글 목록과 같은 구분자로 낱말을 잇는다. JSON · 바이너리는 이 표시와 상관없이 값 그대로 싣는다.
         */
        static constexpr uint32 kElementText = 1u << 20;
        /**
         * @brief 글 칸이 JSON 값의 원문(한 줄)입니다(`PROPERTY( RawJSON )`). `"글"` 의 따옴표 · `true` · `[1,2]` 가 그대로 남아 다시 쓰면 같은 값이다.
         * @details 빈 글은 적지 않은 것이다. 열린 이름 목록(`kExtraAttributes`)의 값 칸에 달면 목록이 받는 값도 원문이다. XML · 바이너리는 이 표시와 상관없이 글로 싣는다.
         */
        static constexpr uint32 kRawJSON = 1u << 21;

        /** @brief 비트 자리(`1u << 자리`)마다 플래그 이름입니다. 진단 · 문서가 이 표 하나를 읽는다. */
        static constexpr const utf8* kNames[] = { "HasMinRange", "HasMaxRange", "ReadOnly", "XMLAttribute", "AssetPath", "Transient", "SkipIfEmpty", "Replicated", "Required",
                                                  "InheritKey", "SaveGame", "Interp", "RuntimeState", "RequiredAtRoot", "InheritParent", "LooseNumber", "ExtraAttributes",
                                                  "ChildElement", "RepeatedElement", "NonEmpty", "ElementText", "RawJSON" };
        static_assert( ( kRawJSON << 1 ) == ( 1u << SW_COUNT_OF( kNames ) ), "kNames must have one name per flag bit" );
    };

    /// @brief `PROPERTY()` 에 적은 런타임 메타데이터입니다. 기본값, 범위, 직렬화 · 복제 · 세이브 플래그를 담습니다.
    struct SW_API PropertyMetadata
    {
        /** @brief 에디터 메타데이터(`PropertyEditorMetadata.h`)입니다. 타입을 등록할 때 붙고, 없으면 nullptr 입니다. 읽기는 `getEditor` 로. */
        const PropertyEditorMetadata* _pEditor;
        /**
         * @brief `PROPERTY( Default = "..." )` 에 적은 글입니다. 문서 · 덤프용이고, 적용은 `_pApplyDefault` 가 합니다.
         */
        string _defaultValue;
        /**
         * @brief 에셋이 이 프로퍼티를 생략할 때 기본값을 넣는 함수입니다. `Default` 가 없으면 nullptr 입니다.
         * @details 생성기가 칸 타입의 리터럴(문자열은 따옴표, 열거는 `Enum::이름`, 나머지는 적은 식)로 내므로 오타 · 타입이 맞지 않는 기본값은
         *          런타임 경고가 아니라 컴파일 오류다(언리얼 메타 `DefaultValue` 는 글이라 로드 때에야 드러난다). C++ 멤버 초기화자와는 별개다.
         */
        PropertyDefaultApplyFunction _pApplyDefault;
        /** @brief 에셋 칸의 대상 종류입니다(파서가 `AssetRef<T>` 칸에 적는다). */
        string _assetType;
        /** @brief `CatalogKey<T>` 칸의 항목 종류 이름 `T` 입니다(파서가 적는다). 참조 표(`DataCatalogReferenceRules`)의 `<CatalogKey tag>` 로 카탈로그를 찾는다. 아니면 빈 글이다. */
        string _catalogKeyTag;
        /** @brief `RepNotify = fn` 에 적은 메서드 이름입니다. 받은 값으로 바꾼 뒤 이 메서드를 부르며, 호출은 `PropertyInfo::_pRepNotify` 가 맡습니다. */
        hashed_string _repNotify;
        /**
         * @brief `NameSource = …` 에 적은 이름 표의 출처입니다(`PropertyNameSource`). 비면 이름 칸이 아니거나 표가 없다.
         * @details 검증(`ReflectionValidation`)과 인스펙터 고르기 목록이 함께 읽어서 에디터 메타데이터가 아니라 런타임 메타데이터에 둔다. 에디터 단위는 타입 등록과 따로 붙는다.
         */
        hashed_string _nameSource;
        /** @brief 자식 원소 목록 칸(`kChildElement`)의 줄 이름입니다(`PROPERTY( ItemElement = "node" )`). 비면 `item` 이다. */
        string _itemElement;
        /**
         * @brief 필드 이름 꼴 허용 범위(`PROPERTY( Min = "-_halfSize", Max = "_halfSize" )`)의 아래 · 위 경계를 인스턴스에서 읽는 함수입니다. 없으면 nullptr 입니다.
         * @details 경계가 실행 시간에 정해지므로 숫자(`_minRange`) 하나로는 담지 못한다. 생성기가 같은 타입의 필드 하나를 가리키는 경계에만 만든다.
         *          이름을 실행 시간에 찾지 않고 컴파일된 멤버 읽기라, 이름이 틀리면 생성된 코드가 컴파일되지 않는다. 숫자 경계(`kHasMinRange`)와 함께 있지 않다.
         *          읽기 공통 끝도 이 경계를 지키므로 Shipping 에도 있다(`computeAllowedRange`).
         *          바깥 타입의 필드를 가리키는 경계와 성분 목록(`"-_a, 0, -_a"`)은 레이아웃 스키마만 쓴다(인스펙터는 바깥 인스턴스를 모르고 벡터 성분에 범위를 두지 않는다).
         */
        PropertyRangeReadFunction _pReadMinRange;
        PropertyRangeReadFunction _pReadMaxRange;
        /**
         * @brief `EditCondition` 식을 판정하는 함수입니다. 조건이 없으면 nullptr 입니다. 글(`PropertyEditorMetadata::_editCondition`)은 문서 · 덤프용입니다.
         * @details 생성기가 멤버 읽기와 칸 타입으로 한정한 열거자로 내므로 없는 이름 · 열거자는 컴파일 오류다. 비공개 칸을 읽으려면 `DescProvider<T>` 안에서 나가야 해서
         *          에디터 메타데이터 단위가 아니라 등록 단위에 있다(포인터 하나).
         */
        PropertyEditConditionFunction _pEditCondition;
        float32                       _minRange;
        float32                       _maxRange;
        /**
         * @brief 문자열 · 컨테이너 최대 길이입니다(`PROPERTY( MaxCount = 32 )`, `MaxCount = kMaxSlotCount`). 적지 않았으면 0 입니다.
         * @details 레이아웃 스키마가 쓰기와 읽기에서 지키는 상한과 같은 값이고, JSON · XML · 이진 읽기는 읽기 공통 끝(`PropertyConstraints::isReadAccepted`)이 넘는 길이를 거절한다.
         *          세는 길이는 `PropertyInfo::readMaxCountLength` 이다. 상수 이름으로 적으면 생성기가 그 상수의 값을 넣으므로
         *          상한을 C++ 상수와 애노테이션 두 곳에 숫자로 적지 않습니다.
         */
        uint32 _maxCount;
        /** @brief `PROPERTY( Units = … )` 의 저장 단위입니다(없으면 None). 표 · 변환은 `ReflectUnit.h`. 자유 글 단위(`Meta = "Units=HP"`)는 커스텀 메타로 남는다. */
        ReflectUnitType _unit;
        /** @brief 켜진 플래그(`PropertyMetadataFlag`) 비트입니다. 서술자(`PropertyMetadataDesc::_flags`)와 같은 비트라 등록이 그대로 옮긴다. */
        uint32 _flags;

        /** @brief 범위와 플래그를 끈 기본값으로 만듭니다. */
        PropertyMetadata() noexcept;

        /** @brief @p flag(`PropertyMetadataFlag` 비트를 OR 한 값)의 비트가 하나라도 켜졌으면 true 입니다. */
        bool hasFlag( const uint32 flag ) const noexcept { return ( _flags & flag ) != 0; }

        /** @brief 허용 범위의 경계를 하나라도 적었는지(숫자 경계든 필드 경계든)입니다. 인스턴스 없이 묻습니다. */
        bool hasAllowedRange() const noexcept
        {
            return hasFlag( PropertyMetadataFlag::kHasMinRange | PropertyMetadataFlag::kHasMaxRange ) || _pReadMinRange != nullptr || _pReadMaxRange != nullptr;
        }

        /**
         * @brief 이 프로퍼티를 가진 객체 @p pOwner 에서 허용 범위를 풉니다. 숫자 경계는 그 값, 필드 경계는 그 필드의 지금 값입니다.
         * @details 인스펙터의 막기와 읽기 공통 끝(`PropertyConstraints::isWithinDeclaredRanges`)이 이 함수 하나로 범위를 얻는다 — 둘이 따로 풀면 필드 경계를 한쪽만 지킨다.
         *          필드 경계가 있으면 @p pOwner 가 있어야 한다. 없으면 호출 오류로 멈춘다(Release 포함).
         */
        PropertyAllowedRange computeAllowedRange( const void* pOwner ) const noexcept;

        /**
         * @brief 필드 경계(`_pReadMinRange` · `_pReadMaxRange`)가 경계 필드의 값 @p value 를 범위 숫자로 읽습니다. 생성 코드가 부릅니다.
         * @details 경계와 견주는 값은 `ReflectBuiltinInfo::readNumber` 의 숫자이므로 같은 규칙으로 읽는다 — 압축 타입 · 각(`Radians`)은 성분 실수(각은 도)다.
         *          시간 길이는 범위를 받는 칸의 `Units` 로 센 수다(`PropertyInfo::readNumber` 와 같은 규칙). @p kSiteKeyUnitNanoseconds 는 그 칸의 단위이고, 시간 길이 칸이 아니면 0 이다.
         *          시간 길이 칸과 다른 칸이 서로를 경계로 삼으면 단위가 달라 컴파일이 멈춘다.
         */
        template <int64 kSiteKeyUnitNanoseconds, typename T>
        [[nodiscard]] static float64 toRangeNumber( const T value ) noexcept
        {
            static_assert( std::is_same_v<T, Duration> == ( kSiteKeyUnitNanoseconds != 0 ), "a Duration field takes its range only from another Duration field" );
            if constexpr ( std::is_same_v<T, Duration> )
                return value.toKeyUnit( kSiteKeyUnitNanoseconds );
            else if constexpr ( kIsPackedValue<T> )
                return static_cast<float64>( PackedValueTraits<T>::toFloats( value )._valueArray[0] );
            else
                return static_cast<float64>( value );
        }

        /** @brief 저작 저장(`SerializePurpose::Authoring`)이 쓰는 칸이면 true 입니다. 저장 목적 판정과 쿠킹 배치 해시(`TypeInfo::getSchemaLayoutHash`)가 같은 칸을 보게 여기 하나다. */
        bool isAuthored() const noexcept { return hasFlag( PropertyMetadataFlag::kTransient | PropertyMetadataFlag::kRuntimeState ) == false; }

        /** @brief 에디터 메타데이터입니다. 붙지 않았으면 기본값(`PropertyEditorMetadata::getDefault`)입니다. */
        const PropertyEditorMetadata& getEditor() const noexcept;
    };

    /** @brief 런타임 메서드 메타데이터의 플래그 비트입니다(`FunctionMetadata::_flags` · `FunctionDesc::_flags`, 이름 약속은 `PropertyMetadataFlag`). */
    struct FunctionMetadataFlag
    {
        static constexpr uint8 kReliable    = 1u << 0;
        static constexpr uint8 kValidate    = 1u << 1;
        static constexpr uint8 kConstructor = 1u << 2; ///< REFLECT 타입의 생성자 호출기다. objPtr 에 placement new 한다
        static constexpr uint8 kStatic      = 1u << 3; ///< C++ static 멤버 함수(`TypeDescFlag::kStatic` 의 함수 라이브러리 타입과 다르다)
        static constexpr uint8 kConst       = 1u << 4; ///< const 멤버 함수
        static constexpr uint8 kCommand     = 1u << 5; ///< `FUNCTION( Command )` — 명령 트랙의 바이트(리플레이 — 바깥 입력)가 이름으로 부를 수 있다(`GameCommandCall`)
    };

    /// @brief `FUNCTION()` 에 적은 런타임 메타데이터입니다. NetRole, static, const 를 담습니다.
    struct SW_API FunctionMetadata
    {
        /** @brief 에디터 메타데이터(`PropertyEditorMetadata.h`)입니다. 타입을 등록할 때 붙고, 없으면 nullptr 입니다. 읽기는 `getEditor` 로. */
        const FunctionEditorMetadata* _pEditor;
        /**
         * @brief `MaxCallsPerSecond = N` — 원격 호출 서버가 연결마다 이 함수에 거는 초당 상한(`RemoteCallServer`). 0 은 적지 않았다는 뜻이다.
         * @details 적지 않은 함수는 연결 상한(`RemoteCallServerDesc`)만 받는다 — 함수 상한의 기본값이 아니라 "함수 상한 없음" 이라는 계약이다.
         */
        uint32          _maxCallsPerSecond;
        FunctionNetRole _netRole;
        uint8           _flags; ///< 켜진 `FunctionMetadataFlag` 비트

        /** @brief 플래그를 끈 기본값으로 만듭니다. */
        FunctionMetadata() noexcept;

        /** @brief @p flag(`FunctionMetadataFlag` 비트를 OR 한 값)의 비트가 하나라도 켜졌으면 true 입니다. */
        bool hasFlag( const uint8 flag ) const noexcept { return ( _flags & flag ) != 0; }

        /** @brief 에디터 메타데이터입니다. 붙지 않았으면 기본값(`FunctionEditorMetadata::getDefault`)입니다. */
        const FunctionEditorMetadata& getEditor() const noexcept;
    };
} // namespace sw
