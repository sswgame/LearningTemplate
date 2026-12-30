/**
 * @file PropertyMetadata.h
 * @brief `REFLECT()` · `PROPERTY()` · `FUNCTION()` 에 적은 런타임 메타데이터(속성 키 표)입니다. 기본값, 범위, 직렬화 · 복제 · 세이브 플래그를 담습니다.
 * @details 깃발 비트와 글 멤버는 애노테이션 키 표(`PredefinedAnnotationField.xxx`)의 줄이 만든다. 속성 키를 더할 때마다 바뀌는 구조라 `TypeInfo.h` 에서 갈랐습니다. `TypeInfo.h` 는
 *          `ReflectMetadataBox` 로 이 구조를 값처럼 들 뿐 정의를 모르므로, `GameObject.h` · `Component.h` 를 거쳐 그 헤더를 읽는 TU 는
 *          이 파일이 바뀌어도 다시 컴파일되지 않습니다. 메타데이터 칸(`info._metadata->hasFlag( … )` 등)을 읽거나 쓰는 TU 만 이 파일을 include 합니다.
 *          생성 코드는 `Foundation/Reflection/GeneratedCodeFoundationIncludes.h` 가 include 합니다.
 *          에디터 · 문서만 읽는 칸(카테고리 · 툴팁 · 커스텀 메타 · 편집 조건 · 슬라이더 범위)은 옆 표(`PropertyEditorMetadata.h`)에 있고 여기서는 포인터(`_pEditor`)로만
 *          가리킨다 — 그래서 이 구조체들의 배치는 구성(개발 · 배포)마다 같다(언리얼 `WITH_METADATA` 는 같은 칸을 `#if` 로 가른다).
 */
#pragma once
#include "Core/Base/EnumUtil.h"
#include "Core/CoreFwd.h"
#include "Core/Math/PackedValues.h"
#include "Core/ReflectionSchema/ReflectionConstants.h"
#include "Core/String/Name/hashed_string.h"

#include "Foundation/Reflection/ReflectMetadataBox.h"
#include "Foundation/Reflection/ReflectionEnumMacros.h"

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
         *          이 값을 머리에 싣고, 옛 판은 이 타입에 등록한 패치 사슬(`FormatUpgradeStep::makeTypePatch`)이 올린다.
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
     * @brief 런타임 프로퍼티 깃발의 비트 자리입니다. 표(`PredefinedAnnotationField.xxx`)의 FLAG 줄이 줄 순서대로 앞 자리 다음을 하나씩 갖는다.
     * @details 자리가 모자라면 `PropertyMetadataFlag` 의 상수 식이 컴파일되지 않는다. 비트 값을 저장하거나 해시하는 곳은 없어 줄을 더하거나 옮겨도 데이터가 바뀌지 않는다.
     */
    enum class PropertyMetadataFlagBit : uint8
    {
        LastFixed = 4, ///< 표 밖 깃발(`PropertyMetadataFlag` 의 앞 다섯)이 쓰는 마지막 자리
#define REGISTER_PROPERTY_FLAG( Key, Member ) Key,
#include "Core/ReflectionSchema/PredefinedAnnotationField.xxx"
    };

    /**
     * @brief 런타임 프로퍼티 메타데이터의 플래그 비트입니다(`PropertyMetadataValues::_flags`).
     * @details 애노테이션 키의 깃발은 표(`PredefinedAnnotationField.xxx`)의 FLAG 줄에서 나오고 이름이 키 철자다. 뜻은 그 줄의 설명에 있다. 여기 적은 다섯은 값이 있는 키 · 칸 형식에서 생성기가 정하는 깃발이다.
     *          진단(`TypeRegistry::describeType`)은 열거자 이름을 그대로 찍는다(`ENUM()` — 이름 표를 따로 두지 않는다). 비트를 OR 한 값도 이 형식이다
     *          (`EnumUtil`, 연산자는 `FlagOps.gen.h` 를 받는 위층 TU 에만 열린다 — 이 헤더와 Foundation `.cpp` 는 `EnumUtil` 만 쓴다).
     */
    ENUM( Flags )
    enum class PropertyMetadataFlag : uint32
    {
        None = 0,
        /**
         * @brief 아래 경계와 위 경계를 각각 적었는지입니다(`PROPERTY( Min = … )`, `Max = …`). 적은 쪽만 막습니다.
         * @details 경계 표시를 하나로 합치면 `Min = 0` 만 적은 프로퍼티의 위 경계가 기본값 1 로 남아, 인스펙터가 그 값을 1 에서 막는다.
         *          슬라이더는 두 경계가 모두 있을 때만 그린다(`PropertyEditorMetadata::hasFullUIRange`).
         */
        HasMinRange = 1u << 0,
        HasMaxRange = 1u << 1,
        /** @brief 선언하지 않은 이름의 속성 · 키를 모두 받는 목록 칸입니다(칸 형식 `ExtraAttributeList<T>`). 원소 구조체의 첫 칸이 이름, 둘째 칸이 값이다(`XMLFields::readProperties` · `JSONFields`). */
        ExtraAttributes = 1u << 2,
        /** @brief XML 에서 부모 바로 아래 되풀이하는 자식 원소의 목록입니다(`PROPERTY( XMLForm = Repeated )`). 원소 이름은 칸 이름이다. */
        RepeatedElement = 1u << 3,
        /**
         * @brief XML 원소의 본문 글이 값인 칸입니다(`PROPERTY( XMLForm = Text )`, `<layer name="cost">1 2 3</layer>`). 형식마다 하나다.
         * @details 빈 본문은 적지 않은 것이다. 목록 칸은 속성 글 목록과 같은 구분자로 낱말을 잇는다. JSON · 바이너리는 이 표시와 상관없이 값 그대로 싣는다.
         */
        ElementText = 1u << 4,
#define REGISTER_PROPERTY_FLAG( Key, Member ) Key = 1u << static_cast<uint32>( PropertyMetadataFlagBit::Key ),
#include "Core/ReflectionSchema/PredefinedAnnotationField.xxx"
    };

    /** @brief 런타임 프로퍼티 메타데이터 가운데 상수로 옮길 수 있는 값입니다. 서술자(`PropertyDesc::MetadataDesc`)와 등록된 정보(`PropertyMetadata`)가 이 묶음을 함께 써서 등록은 대입 한 번이다. */
    struct PropertyMetadataValues
    {
        PropertyMetadataFlag _flags{ PropertyMetadataFlag::None }; ///< 켜진 `PropertyMetadataFlag` 비트
        float32              _minRange{ 0.0f };
        float32              _maxRange{ 1.0f };
        /** @brief `PROPERTY( Units = … )` 의 저장 단위입니다(없으면 None). 표 · 변환은 `ReflectUnit.h`. 자유 글 단위(`Meta = "Units=HP"`)는 커스텀 메타로 남는다. */
        ReflectUnitType _unit{};
        /**
         * @brief 문자열 · 컨테이너 최대 길이입니다(`PROPERTY( MaxCount = 32 )`, `MaxCount = kMaxSlotCount`). 적지 않았으면 0 입니다.
         * @details 레이아웃 스키마가 쓰기와 읽기에서 지키는 상한과 같은 값이고, JSON · XML · 이진 읽기는 읽기 공통 끝(`PropertyConstraints::isReadAccepted`)이 넘는 길이를 거절한다.
         *          세는 길이는 `PropertyInfo::readMaxCountLength` 이다. 상수 이름으로 적으면 생성기가 그 상수의 값을 넣으므로
         *          상한을 C++ 상수와 애노테이션 두 곳에 숫자로 적지 않습니다.
         */
        uint32 _maxCount{ 0 };
        /**
         * @brief 필드 이름 꼴 허용 범위(`PROPERTY( Min = "-_halfSize", Max = "_halfSize" )`)의 아래 · 위 경계를 인스턴스에서 읽는 함수입니다. 없으면 nullptr 입니다.
         * @details 경계가 실행 시간에 정해지므로 숫자(`_minRange`) 하나로는 담지 못한다. 생성기가 같은 타입의 필드 하나를 가리키는 경계에만 만든다.
         *          이름을 실행 시간에 찾지 않고 컴파일된 멤버 읽기라, 이름이 틀리면 생성된 코드가 컴파일되지 않는다. 숫자 경계(`HasMinRange`)와 함께 있지 않다.
         *          읽기 공통 끝도 이 경계를 지키므로 Shipping 에도 있다(`PropertyMetadata::computeAllowedRange`).
         *          바깥 타입의 필드를 가리키는 경계와 성분 목록(`"-_a, 0, -_a"`)은 레이아웃 스키마만 쓴다(인스펙터는 바깥 인스턴스를 모르고 벡터 성분에 범위를 두지 않는다).
         */
        PropertyRangeReadFunction _pReadMinRange{ nullptr };
        PropertyRangeReadFunction _pReadMaxRange{ nullptr };
        /**
         * @brief `EditCondition` · `VisibleCondition` 식을 판정하는 함수입니다. 조건이 없으면 nullptr 입니다. 글(`PropertyEditorMetadata::_editCondition` · `_visibleCondition`)은 거짓일 때 막을지 숨길지를 정한다.
         * @details 생성기가 멤버 읽기와 칸 타입으로 한정한 열거자로 내므로 없는 이름 · 열거자는 컴파일 오류다. 비공개 칸을 읽으려면 `DescProvider<T>` 안에서 나가야 해서
         *          에디터 메타데이터 단위가 아니라 등록 단위에 있다(포인터 하나).
         */
        PropertyEditConditionFunction _pEditCondition{ nullptr };
    };

    /// @brief `PROPERTY()` 에 적은 런타임 메타데이터입니다. 범위, 직렬화 · 복제 · 세이브 플래그를 담습니다.
    struct SW_API PropertyMetadata : PropertyMetadataValues
    {
        /** @brief 에디터 메타데이터(`PropertyEditorMetadata.h`)입니다. 타입을 등록할 때 붙고, 없으면 nullptr 입니다. 읽기는 `getEditor` 로. */
        const PropertyEditorMetadata* _pEditor{ nullptr };

        // 글 멤버(`_assetType` · `_repNotify` …) — 표의 TEXT 줄이 만든다. 뜻은 그 줄의 설명에 있고, 적지 않은 칸은 빈 글이다.
        using Text = string;
        using Name = hashed_string;
#define REGISTER_PROPERTY_TEXT( Key, Type, Member ) Type Member{};
#include "Core/ReflectionSchema/PredefinedAnnotationField.xxx"

        /** @brief @p flag(`PropertyMetadataFlag` 비트를 OR 한 값)의 비트가 하나라도 켜졌으면 true 입니다. */
        bool hasFlag( const PropertyMetadataFlag flag ) const noexcept { return EnumUtil::hasAnyFlag( _flags, flag ); }

        /** @brief 허용 범위의 경계를 하나라도 적었는지(숫자 경계든 필드 경계든)입니다. 인스턴스 없이 묻습니다. */
        bool hasAllowedRange() const noexcept
        {
            return hasFlag( EnumUtil::setFlag( PropertyMetadataFlag::HasMinRange, PropertyMetadataFlag::HasMaxRange ) ) || _pReadMinRange != nullptr || _pReadMaxRange != nullptr;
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
                return static_cast<float64>( PackedValueTraits<T>::toFloats( value )._arrValue[0] );
            else
                return static_cast<float64>( value );
        }

        /** @brief 저작 저장(`SerializePurpose::Authoring`)이 쓰는 칸이면 true 입니다. 저장 목적 판정과 쿠킹 배치 해시(`TypeInfo::getSchemaLayoutHash`)가 같은 칸을 보게 여기 하나다. */
        bool isAuthored() const noexcept { return hasFlag( EnumUtil::setFlag( PropertyMetadataFlag::NoSave, PropertyMetadataFlag::RuntimeState ) ) == false; }

        /** @brief 에디터 메타데이터입니다. 붙지 않았으면 기본값(`PropertyEditorMetadata::getDefault`)입니다. */
        const PropertyEditorMetadata& getEditor() const noexcept;
    };

    /** @brief 런타임 메서드 깃발의 비트 자리입니다(규칙은 `PropertyMetadataFlagBit`). */
    enum class FunctionMetadataFlagBit : uint8
    {
        LastFixed = 2, ///< 표 밖 깃발(`FunctionMetadataFlag` 의 앞 셋)이 쓰는 마지막 자리
#define REGISTER_FUNCTION_FLAG( Key, Member ) Key,
#include "Core/ReflectionSchema/PredefinedAnnotationField.xxx"
    };

    /** @brief 런타임 메서드 메타데이터의 플래그 비트입니다(`FunctionMetadataValues::_flags`). 애노테이션 키의 깃발은 표의 FLAG 줄에서 나오고, 여기 적은 셋은 선언에서 읽은 사실이다. */
    ENUM( Flags )
    enum class FunctionMetadataFlag : uint8
    {
        None        = 0,
        Constructor = 1u << 0, ///< REFLECT 타입의 생성자 호출기다. objPtr 에 placement new 한다
        Static      = 1u << 1, ///< C++ static 멤버 함수(`TypeDescFlag::Static` 의 함수 라이브러리 타입과 다르다)
        Const       = 1u << 2, ///< const 멤버 함수
#define REGISTER_FUNCTION_FLAG( Key, Member ) Key = 1u << static_cast<uint32>( FunctionMetadataFlagBit::Key ),
#include "Core/ReflectionSchema/PredefinedAnnotationField.xxx"
    };

    /** @brief 런타임 메서드 메타데이터의 값입니다. 서술자(`FunctionDesc::_metadata`)와 등록된 정보(`FunctionMetadata`)가 함께 쓴다. */
    struct FunctionMetadataValues
    {
        FunctionMetadataFlag _flags{ FunctionMetadataFlag::None }; ///< 켜진 `FunctionMetadataFlag` 비트
        FunctionNetRole      _netRole{ FunctionNetRole::Local };
        /**
         * @brief `MaxCallsPerSecond = N` — 원격 호출 서버가 연결마다 이 함수에 거는 초당 상한(`RemoteCallServer`). 0 은 적지 않았다는 뜻이다.
         * @details 적지 않은 함수는 연결 상한(`RemoteCallServer::Desc`)만 받는다 — 함수 상한의 기본값이 아니라 "함수 상한 없음" 이라는 계약이다.
         */
        uint32 _maxCallsPerSecond{ 0 };
    };

    /// @brief `FUNCTION()` 에 적은 런타임 메타데이터입니다. NetRole, static, const 를 담습니다.
    struct SW_API FunctionMetadata : FunctionMetadataValues
    {
        /** @brief 에디터 메타데이터(`PropertyEditorMetadata.h`)입니다. 타입을 등록할 때 붙고, 없으면 nullptr 입니다. 읽기는 `getEditor` 로. */
        const FunctionEditorMetadata* _pEditor{ nullptr };

        /** @brief @p flag(`FunctionMetadataFlag` 비트를 OR 한 값)의 비트가 하나라도 켜졌으면 true 입니다. */
        bool hasFlag( const FunctionMetadataFlag flag ) const noexcept { return EnumUtil::hasAnyFlag( _flags, flag ); }

        /** @brief 에디터 메타데이터입니다. 붙지 않았으면 기본값(`FunctionEditorMetadata::getDefault`)입니다. */
        const FunctionEditorMetadata& getEditor() const noexcept;
    };
} // namespace sw
