/**
 * @file LayoutSerializer.h
 * @brief 스키마 결합형 직렬화입니다. 같은 빌드끼리만 읽는 바이트를 코드 생성기가 타입마다 만든 서술자 표(`LayoutFieldDesc`)로 쓰고, 읽고, 비교합니다.
 * @details
 *          사용자는 스키마를 선언하지 않습니다. 생성기가 `REFLECT()` 타입마다 스키마를 만들어 `TypeInfo::_pLayoutSchema` 에 등록합니다.
 *          필드 타입이 인코딩 표 밖이면(포인터, `MaxCount` 없는 가변 길이, 핸들 등) 스키마 대신 그 이유를 등록합니다.
 *          스키마가 필요한 등록 API 는 기동 때 `findSchema` 로 확인하고, 없으면 이유와 함께 멈춥니다.
 *
 *          스트림은 `[스키마 해시 64 비트][최상위 타입의 필드들]` 입니다. 필드는 선언 순서대로 쓰고 태그와 크기를 붙이지 않습니다.
 *          해시는 생성기가 만든 정규 문자열(필드 이름, 순서, 타입, 범위 키, 열거자)과 `kVersion` 에서 나옵니다.
 *          그래서 필드 순서만 바꿔도 다른 빌드가 쓴 바이트는 `SchemaMismatch` 로 거절됩니다. 필드 순서가 와이어 형식입니다.
 *          롤백과 스냅샷처럼 같은 빌드끼리만 오가는 데이터에 씁니다. 세이브와 에셋은 자기 기술형(`BinarySerializer`)에 둡니다.
 *          다른 해시의 바이트를 읽어야 하는 타입(남겨 둔 스키마 결합형 바이트)은 (타입, 기록된 해시)마다 마이그레이션 함수를 등록한다(`SW_LAYOUT_SCHEMA_MIGRATION`) — 없으면 거절이다.
 *
 *          읽기는 원자적입니다. 대상을 복사한 임시 객체에 읽고, 끝까지 성공했을 때만 옮깁니다. 실패하면 대상은 그대로입니다.
 *          스키마에 없는 필드(Transient, 포인터)는 복사본에서 이어집니다.
 *
 *          스키마가 없는 타입을 `write` · `read` · `equals` · `getSchemaHash` 에 넘기면 이유를 로그에 남기고 프로세스를 멈춥니다(모든 구성).
 *          값 하나(0 해시, 빈 결과)를 대신 돌려주면 핸드셰이크 해시에 그 값이 섞이므로 대체 값을 두지 않습니다.
 */
#pragma once
#include "Core/Base/expected.h"
#include "Core/Serialization/BitWriter.h"

#include "Engine/Base/EngineMinimal.h"

#include "Foundation/Reflection/ReflectMetadataBox.h"
#include "Foundation/Reflection/ReflectTypeName.h"
#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionFwd.h"
#include "Foundation/Reflection/TypeLookupCache.h"

namespace sw
{
    class DynamicBitset;
    struct LayoutFieldDesc; // 스키마는 서술자 표를 포인터로만 든다 — 표를 짓는 생성 코드는 GeneratedCodeIncludes.h 로 LayoutFieldDesc.h 를 읽는다
    class NetMessageChannel;
    struct ReplicatedLayout;

    /** @brief 읽기 결과입니다. `Ok` 가 아니면 대상 객체는 바뀌지 않았습니다. 결과를 버리면 컴파일이 멈춥니다. 로그 이름은 `EnumNameCache::getEnumName` 입니다. */
    ENUM()
    enum class [[nodiscard]] LayoutReadResult : uint8
    {
        Ok,
        SchemaMismatch, ///< 해시가 다릅니다. 필드, 순서, 범위 키가 다른 선언(다른 빌드)이 쓴 바이트입니다
        Truncated,      ///< 스트림이 모자랍니다
        OutOfRange,     ///< 범위 밖 정수 · 개수 · 양자화 칸, 등록되지 않은 열거자, 허용 범위 밖 실수입니다
        ValidateFailed, ///< 읽기 검사(`REFLECT( ReadValidate = fn )`)가 오류를 적었습니다
        TrailingData,   ///< 필드를 다 읽고도 바이트 경계 패딩보다 많은 비트가 남았습니다
        InvalidText,    ///< 글자 필드가 올바른 UTF-8 이 아니거나 NUL 이 있습니다
    };

    /** @brief 스키마가 의존하는 다른 타입의 스키마를 확인한 결과입니다. */
    ENUM()
    enum class LayoutSchemaDependencyState : uint8
    {
        Unknown, ///< 아직 확인하지 않았습니다
        Valid,   ///< 모두 적격입니다
        Missing, ///< 하나라도 없거나 적격이 아닙니다(적격이 아닌 타입 자신도 이 상태입니다)
    };

    /**
     * @brief 생성기가 타입마다 만드는 스키마입니다. `TypeInfo::_pLayoutSchema` 가 가리킵니다.
     * @details 본문은 없고 서술자 표(`LayoutFieldDesc`)와 정규 문자열 · 의존 목록뿐이다. 쓰기 · 읽기 · 비교는 `LayoutSerializer` 의 해석기 하나가 이 표로 한다.
     *          적격이 아닌 타입은 표가 비어 있고 `_pIneligibleReason` 에 이유가 있습니다.
     *          적격 여부와 의존 타입 확인을 `LayoutSerializer::findSchema` 한 곳에 두어, 확인 없이 부르는 길을 만들지 않습니다.
     *          모듈 코드(생성된 표 · 접근 함수)를 가리키므로 모듈을 해제하면 `TypeInfo` 가 이 포인터를 비웁니다.
     */
    struct SW_API LayoutSchema : LayoutSchemaBase
    {
        /** @brief 파생 객체 주소에서 기반 클래스 부분의 주소를 얻습니다. 생성 코드의 캡처 없는 람다입니다(기반이 오프셋 0 이 아닐 수 있다). */
        using BaseCastFunction = const void* ( * )( const void* pObject );

        /** @brief 이 스키마가 실행 시간에 찾아 부르는 다른 타입의 스키마입니다(기반 클래스, 펼치지 못한 중첩 타입). */
        struct SW_API Dependency
        {
            const utf8*     _pFieldName; ///< 오류 메시지에 씁니다. 기반 클래스면 "(base)" 입니다
            hashed_string   _fullyQualifiedName;
            TypeLookupCache _cache; ///< 그 타입을 찾은 답입니다. 레지스트리 세대가 바뀌면 다시 찾습니다

            Dependency( const utf8* pFieldName, const utf8* pTypeFullyQualifiedName );
        };

        const LayoutFieldDesc*  _pField;            ///< 서술자 표입니다. 최상위 필드는 앞 `_fieldCount` 칸입니다
        const utf8*             _pCanonical;        ///< 이 타입 몫의 정규 문자열입니다(`LayoutSchemas.gen.txt` 와 같은 글)
        const utf8*             _pIneligibleReason; ///< 적격이 아니면 이유이고, 적격이면 nullptr 입니다
        const Dependency*       _pDependency;
        BaseCastFunction        _pBaseCast;     ///< 기반 클래스가 있으면 있습니다. 그 스키마는 의존 0 번입니다
        ReflectValidateFunction _pReadValidate; ///< `REFLECT( ReadValidate = fn )` 입니다. 읽기 끝에 부릅니다(에디터 데이터 검증 `DataValidator` 는 부르지 않는다)
        uint32                  _fieldCount;
        uint32                  _dependencyCount;
        /** @brief 의존 스키마를 확인한 결과입니다. 첫 사용이 채우고, 그 뒤로는 원자 읽기 한 번입니다. */
        mutable atomic<LayoutSchemaDependencyState> _dependencyState;
        /** @brief 스키마 해시입니다. 0 이면 아직 셈하지 않았습니다(같은 표에서 늘 같은 값이라 경쟁해 셈해도 같다). */
        mutable atomic<uint64> _schemaHash;
        /**
         * @brief 이 타입의 `PROPERTY( Replicated )` 칸만 든 스키마(복제 스키마)입니다. `Replicated` 칸이 없으면 nullptr 입니다. 타입 전체가 적격이 아니어도 있을 수 있다.
         * @details 생성 코드가 생성자 인자로 건다(`s_replicatedSchema` 이 앞선다). 읽는 길은 `ReplicatedLayout` 하나다.
         */
        const LayoutSchema* _pReplicatedSchema;

        /** @brief 적격 타입의 스키마입니다. 필드가 없으면 @p pField 는 nullptr 입니다. 상수 초기화된다(생성 단위가 등록 코드 없이 정적 객체로 둔다). */
        constexpr LayoutSchema( const LayoutFieldDesc* pField, const uint32 fieldCount, const utf8* pCanonical, const Dependency* pDependency, const uint32 dependencyCount,
                                const BaseCastFunction pBaseCast, const ReflectValidateFunction pReadValidate, const LayoutSchema* pReplicated ) noexcept
            : _pField{ pField }
            , _pCanonical{ pCanonical }
            , _pIneligibleReason{ nullptr }
            , _pDependency{ pDependency }
            , _pBaseCast{ pBaseCast }
            , _pReadValidate{ pReadValidate }
            , _fieldCount{ fieldCount }
            , _dependencyCount{ dependencyCount }
            , _dependencyState{ dependencyCount == 0 ? LayoutSchemaDependencyState::Valid : LayoutSchemaDependencyState::Unknown }
            , _schemaHash{ 0 }
            , _pReplicatedSchema{ pReplicated }
        {
        }
        /** @brief 적격이 아닌 타입입니다. @p pIneligibleReason 은 필드 이름과 이유입니다. */
        constexpr LayoutSchema( const utf8* pIneligibleReason, const LayoutSchema* pReplicated ) noexcept
            : _pField{ nullptr }
            , _pCanonical{ nullptr }
            , _pIneligibleReason{ pIneligibleReason }
            , _pDependency{ nullptr }
            , _pBaseCast{ nullptr }
            , _pReadValidate{ nullptr }
            , _fieldCount{ 0 }
            , _dependencyCount{ 0 }
            , _dependencyState{ LayoutSchemaDependencyState::Missing }
            , _schemaHash{ 0 }
            , _pReplicatedSchema{ pReplicated }
        {
        }

        bool isEligible() const noexcept { return _pIneligibleReason == nullptr; }
    };

    /**
     * @brief 스키마 결합형 직렬화의 진입점입니다. 롤백, 넷 채널, 온라인 메서드 같은 등록 API 가 이것을 부릅니다.
     * @details 타입은 컴파일러 시그니처의 정규 이름(`ReflectTypeName::typeFullyQualifiedName<T>`)과 함수 지역 캐시로 한 번 찾습니다.
     *          스키마가 없거나 적격이 아니면 이유를 로그에 남기고 프로세스를 멈춥니다. 조용히 다른 형식이나 대체 값으로 바꾸지 않습니다.
     *          등록 API 는 기동 때 `findSchema` 로 미리 확인해 그 자리에서 이유를 보여 줍니다.
     */
    class SW_API LayoutSerializer
    {
    public:
        /** @brief 인코딩 규칙(가변 정수 꼴, 양자화 반올림, 스트림 머리)의 버전입니다. 규칙을 바꾸면 이 값을 올려 모든 스키마 해시를 바꿉니다. */
        static constexpr uint32 kVersion = 0;

        // ------------------------------------------------------------------------------
        // 1) 진입점
        // ------------------------------------------------------------------------------
        /** @brief 스키마 해시와 필드를 이어 씁니다. 범위 밖 값이 있으면 false 이고, @p writer 에는 쓰다 만 비트가 남습니다. */
        template <typename T>
        [[nodiscard]] static bool write( const T& object, BitWriter& writer )
        {
            return writeWithSchema( requireSchema<T>(), &object, writer );
        }

        /** @brief @p byteCount 바이트 전체를 한 객체로 읽습니다. `Ok` 일 때만 @p inoutObject 를 바꿉니다. */
        template <typename T>
        [[nodiscard]] static LayoutReadResult read( const uint8* pData, const int32 byteCount, T& inoutObject )
        {
            BitReader reader( pData, byteCount );
            return read( reader, inoutObject );
        }

        /** @brief @p reader 에 남은 비트 전체를 한 객체로 읽습니다. 받은 메시지 본문처럼 읽기 객체를 넘겨받는 쪽이 씁니다. `Ok` 일 때만 @p inoutObject 를 바꿉니다. */
        template <typename T>
        [[nodiscard]] static LayoutReadResult read( BitReader& reader, T& inoutObject )
        {
            const LayoutSchema&    schema    = requireSchema<T>();
            T                      temporary = inoutObject; // 스키마에 없는 필드는 이 복사본에서 이어집니다
            const LayoutReadResult result    = readWithSchema( schema, ReflectTypeName::typeFullyQualifiedName<T>(), reader, &temporary );
            if ( result == LayoutReadResult::Ok )
                inoutObject = std::move( temporary );
            return result;
        }

        /** @brief 스키마와 같은 필드 집합을 선언 순서로 비교합니다. 실수는 비트 패턴으로 봅니다(`LayoutFieldCodec::isBitEqual`). */
        template <typename T>
        [[nodiscard]] static bool equals( const T& a, const T& b )
        {
            return equalsWithSchema( requireSchema<T>(), &a, &b );
        }

        /**
         * @brief `PROPERTY( Step, Min, Max )` 실수 칸에 @p value 를 실으면 받는 쪽이 읽는 값입니다(범위 밖 값은 경계). 쓰기가 거절하는 값(NaN · 무한대) · 범위면 비어 있습니다.
         * @details 보내는 쪽의 예측이 받는 쪽과 같은 값으로 돌게 하거나, 두 값이 같은 바이트로 실리는지 견줄 때 씁니다. 식은 쓰기 · 읽기와 한 벌이라 손으로 다시 적지 않습니다.
         */
        [[nodiscard]] static optional<float32> findSteppedValue( float32 value, float32 minValue, float32 maxValue, float32 step );

        /** @brief 스트림 머리에 싣는 스키마 해시입니다. */
        template <typename T>
        [[nodiscard]] static uint64 getSchemaHash()
        {
            return getSchemaHash( requireSchema<T>() );
        }

        /** @brief 스키마를 찾습니다. 없거나 의존 타입이 적격이 아니면 그 필드와 이유입니다(등록 API 의 기동 확인). */
        template <typename T>
        [[nodiscard]] static expected<const LayoutSchema*> findSchema()
        {
            return findSchemaWith<T>( &LayoutSerializer::findSchema );
        }

        [[nodiscard]] static expected<const LayoutSchema*> findSchema( const TypeInfo& type );
        /** @brief 형식에서 스키마 하나를 고르는 함수입니다(레이아웃 스키마 `findSchema` · 복제 스키마 `ReplicatedLayout::findSchema`). */
        using SchemaLookupFunction = expected<const LayoutSchema*> ( * )( const TypeInfo& type );
        /** @brief 스키마가 적격이고 의존 스키마가 모두 적격인지 확인합니다(첫 확인 뒤로는 원자 읽기 한 번). `findSchema` 과 복제 스키마(`ReplicatedLayout`)가 씁니다. */
        [[nodiscard]] static expected<void> validateSchema( const LayoutSchema& schema );

        // ------------------------------------------------------------------------------
        // 2) 스키마 해시
        // ------------------------------------------------------------------------------
        /** @brief 정규 문자열과 중첩 타입 해시로 스키마 해시(FNV-1a 64)를 계산합니다. @p version 은 보통 `kVersion` 입니다. */
        [[nodiscard]] static uint64 computeSchemaHash( uint32 version, string_view canonical, std::initializer_list<uint64> listNestedHash );
        /** @brief 스키마 해시입니다. 정규 문자열과 의존 스키마의 해시(의존 차례)로 셈하고 스키마에 남겨 둡니다. */
        [[nodiscard]] static uint64 getSchemaHash( const LayoutSchema& schema );

    private:
        /** @brief @p T 를 이름으로 찾아 @p find 로 스키마를 고릅니다. 레이아웃 · 복제 스키마가 같은 찾기 규칙을 쓴다. */
        template <typename T>
        [[nodiscard]] static expected<const LayoutSchema*> findSchemaWith( const SchemaLookupFunction find )
        {
            // 레지스트리를 이름으로 바로 찾는다 — `StaticType()` 은 DLL 밖으로 내보내지 않은 키트 타입에서 링크가 깨지고, 함수 정적 캐시는 감춘 싱글턴이다.
            const TypeInfo* pType = TypeLookupCache{}.find( ReflectTypeName::typeFullyQualifiedName<T>() );
            if ( pType == nullptr )
                return unexpected( Error{ ErrorType::NotFound, "type is not registered", ReflectTypeName::typeFullyQualifiedName<T>().c_str() } );
            return find( *pType );
        }

        /** @brief `findSchemaWith` 가 실패하면 이유를 남기고 멈춥니다(대체 해시 · 빈 바이트를 내면 핸드셰이크와 스냅샷에 그 값이 섞인다). */
        template <typename T>
        static const LayoutSchema& requireSchemaWith( const SchemaLookupFunction find )
        {
            const expected<const LayoutSchema*> schema = findSchemaWith<T>( find );
            if ( schema.has_value() == false )
                stopForMissingSchema( ReflectTypeName::typeFullyQualifiedName<T>(), schema.error() );
            return **schema;
        }

        template <typename T>
        static const LayoutSchema& requireSchema()
        {
            return requireSchemaWith<T>( &LayoutSerializer::findSchema );
        }

        /** @brief 스키마가 없다는 오류를 남기고 프로세스를 멈춥니다. 모든 구성에서 돌아오지 않습니다. */
        [[noreturn]] static void  stopForMissingSchema( const hashed_string& fullyQualifiedName, const Error& reason );
        [[nodiscard]] static bool writeWithSchema( const LayoutSchema& schema, const void* pObject, BitWriter& writer );
        /** @brief 머리의 스키마 해시가 다르면 (@p typeFullyQualifiedName, 그 해시)의 마이그레이션(`SW_LAYOUT_SCHEMA_MIGRATION`)으로 읽고, 없으면 `SchemaMismatch` 입니다. */
        [[nodiscard]] static LayoutReadResult readWithSchema( const LayoutSchema& schema, const hashed_string& typeFullyQualifiedName, BitReader& reader, void* pObject );
        [[nodiscard]] static bool             equalsWithSchema( const LayoutSchema& schema, const void* pA, const void* pB );

        // 스키마 해시 머리 없이 필드만 쓰고 읽는다. 같은 스키마임을 핸드셰이크가 확인한 채널(`NetMessageChannel`) 안에서만 뜻이 있으므로 그 클래스만 부른다 —
        // 다른 길로 머리 없는 바이트를 만들면 다른 빌드의 바이트를 거절할 자리가 사라진다.
        friend class NetMessageChannel;
        friend struct ReplicatedLayout;
        friend struct NetMessageBodyCodec; // 게임 넷 메시지 본문 — 라우터가 표 판(스키마 해시 포함)을 상대와 맞춘 뒤에만 처리기에 넘긴다(`NetMessageBodyDesc`)
        template <typename T>
        [[nodiscard]] static bool writeBody( const T& object, BitWriter& writer )
        {
            return writeBodyWithSchema( requireSchema<T>(), &object, writer );
        }
        template <typename T>
        [[nodiscard]] static LayoutReadResult readBody( BitReader& reader, T& inoutObject )
        {
            return readBody( requireSchema<T>(), reader, inoutObject );
        }
        /** @brief 스키마를 이미 찾은 호출자(`NetMessageChannel` 이 등록 확인에 같은 스키마를 쓴다)가 레지스트리를 다시 찾지 않게 한다. */
        template <typename T>
        [[nodiscard]] static LayoutReadResult readBody( const LayoutSchema& schema, BitReader& reader, T& inoutObject )
        {
            T                      temporary = inoutObject;
            const LayoutReadResult result    = readBodyWithSchema( schema, ReflectTypeName::typeFullyQualifiedName<T>(), reader, &temporary );
            if ( result == LayoutReadResult::Ok )
                inoutObject = std::move( temporary );
            return result;
        }
        [[nodiscard]] static bool writeBodyWithSchema( const LayoutSchema& schema, const void* pObject, BitWriter& writer );
        /** @brief 필드를 읽고 남은 비트를 거절한 뒤, @p typeFullyQualifiedName 형식의 읽은 뒤 처리기(`SerializePostReadEntry`)를 부릅니다. */
        [[nodiscard]] static LayoutReadResult readBodyWithSchema( const LayoutSchema& schema, const hashed_string& typeFullyQualifiedName, BitReader& reader, void* pObject );
        /** @brief 필드만 읽고 남은 비트는 보지 않습니다 — 복제 상태 뒤에 다른 값이 이어지는 메시지(`ReplicatedLayout::readFull`)가 씁니다. */
        [[nodiscard]] static LayoutReadResult readPropertiesWithSchema( const LayoutSchema& schema, BitReader& reader, void* pObject );
        /** @brief 최상위 필드 @p fieldIndex 하나를 비교합니다(바뀐 칸 비트). */
        [[nodiscard]] static bool equalsFieldWithSchema( const LayoutSchema& schema, uint32 fieldIndex, const void* pA, const void* pB );
    };
} // namespace sw
