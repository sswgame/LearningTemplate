/**
 * @file PropertySerializer.h
 * @brief 프로퍼티 값 하나(비트필드 · 컨테이너 · 값)를 옮기고 · 견주고 · 글과 바이트로 쓰고 읽습니다. 저장 목적마다 쓰는 칸을 고르는 판정도 여기 있습니다.
 */
#pragma once
#include "Engine/Base/EngineMinimal.h"
#include "Engine/Data/Serialization/Serializer/ValueSerializer.h"

#include "Foundation/Reflection/PropertyMetadata.h"

namespace sw
{
    /** @brief 칸 하나를 글 형식(XML · JSON · 칸 글)으로 옮기는 갈래입니다. 열거 차례가 판정 차례이고, 갈래마다의 판정과 글은 `PropertySerializer::FieldOps` 한 표에 있다. */
    ENUM()
    enum class PropertyFieldCategory : uint8
    {
        BitField,        ///< 그 비트 하나(불리언)
        Optional,        ///< 원소 0 · 1 개(`findOptional`). 원소를 칸의 값 하나로 쓴다
        Container,       ///< 래퍼가 있는 컨테이너
        KeyUnitDuration, ///< 칸의 `Units` 로 센 시간 길이 수(`isKeyUnitDuration`)
        Value,           ///< 값 하나(처리기 · 열거형 · 구조체)
        Count,
    };

    struct PropertySerializer
    {
        /** @brief 칸 @p prop 의 갈래입니다. 비트필드 → optional → 컨테이너 → 시간 길이 → 값 차례로 고른다(래퍼 없는 컨테이너는 값이다). */
        [[nodiscard]] SW_API static PropertyFieldCategory classifyProperty( const PropertyInfo& prop );
        /** @brief 칸의 글을 값 형식이 아니라 칸의 규칙(비트 하나 · `Units`)이 정하면 true 입니다. 글 형식은 그런 칸을 `formatPropertyText` · `applyPropertyText` 의 글 하나로 옮긴다. */
        [[nodiscard]] static bool usesFieldText( const PropertyInfo& prop );

        /**
         * @brief 글 형식이 적지 않은 칸을 맞춥니다. optional 칸은 비우고(적지 않은 칸은 빈 값이다) 나머지는 지금 값 그대로 둡니다.
         */
        static void applyPropertyDefault( const PropertyInfo& prop, MutableObjectAddress instance );

        // ------------------------------------------------------------------------------
        // optional 칸(`optional<T>`): 원소 0 · 1 개인 시퀀스다(`OptionalWrapper`). 바이너리 · 차이 저장은 컨테이너 길을 그대로 타고,
        // 글 형식(XML 속성 · JSON 키)은 원소를 칸의 값 하나로 쓰며 비었으면 칸을 적지 않는다(언리얼 `FOptionalProperty` 의 글 꼴과 같다).
        // ------------------------------------------------------------------------------
        /** @brief 중첩이 아닌 optional 칸이면 그 래퍼, 아니면 nullptr 입니다. */
        [[nodiscard]] SW_API static const ISequenceContainerWrapper* findOptional( const PropertyInfo& prop );
        /** @brief optional 칸이 비었으면 true 입니다. optional 이 아닌 칸은 false 입니다(글 형식이 그 칸을 적을지 고른다). */
        [[nodiscard]] SW_API static bool isOptionalEmpty( const PropertyInfo& prop, ObjectAddress instance );

        // ------------------------------------------------------------------------------
        // 프로퍼티 값 하나: 비트필드, 컨테이너, 값 세 경우를 한 벌로 처리한다. 직렬화기 셋, 프리팹 오버라이드 도구, 인스펙터가 함께 쓴다
        // (비트필드를 바이트째 비교하고 옮기면 같은 바이트의 다른 플래그까지 바뀐다).
        // ------------------------------------------------------------------------------
        /** @brief 한 인스턴스의 프로퍼티 값을 다른 인스턴스로 옮깁니다(같은 타입). 비트필드는 그 비트만, 컨테이너는 원소째 옮깁니다. 두 주소는 프로퍼티를 가진 객체의 주소입니다. */
        [[nodiscard]] SW_API static bool copyPropertyValue( const PropertyInfo& prop, ObjectAddress sourceInstance, MutableObjectAddress destinationInstance, const SerializeContext& context );
        /**
         * @brief @p type 이 선언한 저작 칸(`PropertyMetadata::isAuthored` — NoSave · RuntimeState 가 아닌 칸)을 같은 타입의 @p sourceInstance 에서 @p destinationInstance 로 옮깁니다. 기반 타입의 칸은 옮기지 않습니다.
         * @details 실행 중에 세운 사본(서버가 접속마다 세운 몸)이 씬의 원본 설정을 받는 자리다(언리얼 `UEngine::CopyPropertiesForUnrelatedObjects` 의 같은 클래스 판).
         *          설정 칸을 손으로 하나씩 적으면 새 설정이 컴파일 검사 없이 사본에서 빠진다.
         * @return 옮기지 못한 칸이 있으면 false 입니다(나머지는 옮긴다).
         */
        [[nodiscard]] SW_API static bool copyAuthoredProperties( const TypeInfo& type, ObjectAddress sourceInstance, MutableObjectAddress destinationInstance );
        /**
         * @brief 두 인스턴스의 프로퍼티 값이 같은지 확인합니다. 비트필드는 그 비트만 비교합니다. 두 주소는 프로퍼티를 가진 객체의 주소입니다.
         * @details 값 비교는 이 함수 하나다(diff · 프리팹 덮어쓰기 · 인스펙터의 기본값 · 혼합 값 표시) — 형식이 정한 길로 값을 바로 견주고, 처리기만 아는 값만 바이트로 옮겨 견준다.
         *          구조체 안의 칸은 @p context 의 저장 목적이 다루는 것만 본다. 옮길 수 없는 값(`canCarryProperty` 가 거짓)은 같은지 알 수 없어 다르다고 답한다.
         */
        SW_API static bool isPropertyValueEqual( const PropertyInfo& prop, ObjectAddress instanceA, ObjectAddress instanceB, const SerializeContext& context );
        /**
         * @brief 칸 하나를 @p defaults 의 값으로 되돌립니다. 값이 이미 같거나 옮길 수 없는 칸(`canCarryProperty` 가 거짓)은 그대로 둡니다.
         * @details `XMLFields` · `JSONFields` 의 `readProperties` 가 적지 않은 칸을 형식의 기본값으로 되돌릴 때 쓴다. 새 인스턴스면 비교 한 번으로 끝난다.
         * @return 옮기지 못했으면 false 입니다.
         */
        [[nodiscard]] SW_API static bool restorePropertyValue( const PropertyInfo& prop, ObjectAddress defaults, MutableObjectAddress instance, const SerializeContext& context );
        /**
         * @brief 텍스트 하나를 프로퍼티 값으로 씁니다(비트필드는 그 비트만). 시간 길이 칸은 칸의 `Units` 로 읽습니다(`readKeyUnitDuration`). 읽지 못하면 false 이고 값은 그대로입니다.
         *        컨테이너는 optional 칸만 받습니다(글을 원소로 읽어 값을 채운다. 읽지 못하면 비운다).
         */
        [[nodiscard]] SW_API static bool applyPropertyText( const PropertyInfo& prop, MutableObjectAddress instance, string_view text, const SerializeContext& context );
        /**
         * @brief 반영 형식 @p object 의 칸 @p propertyName(상속 칸 포함)에 글을 저작 목적으로 씁니다. 칸이 없거나 읽지 못하면 false 입니다.
         * @details 쿠킹 · 도구가 전용 setter 없이 배포 컴포넌트의 칸을 채우는 자리다(언리얼 `FProperty::ImportText_Direct`).
         */
        template <typename TObject>
        [[nodiscard]] static bool applyPropertyText( TObject& object, const hashed_string& propertyName, string_view text )
        {
            const PropertyInfo* const pInfo = TObject::StaticType()->findProperty( propertyName );
            return pInfo != nullptr && applyPropertyText( *pInfo, MutableObjectAddress{ &object }, text, SerializeContext::getDefault( SerializePurpose::Authoring ) );
        }

        // ------------------------------------------------------------------------------
        // 시간 길이 칸(`Duration`): 바깥 글(JSON · XML · 콘솔)의 수는 칸의 `PROPERTY( Units = … )` 로 읽고 쓴다(`PropertyInfo::getDurationKeyUnit`).
        // 언리얼 `FTimespan` 이 틱 하나를 들듯 메모리는 나노초 하나이고, 단위는 선언이 정한다(언리얼 `ForceUnits`). 파서가 시간 단위 없는 칸을 멈추므로 여기서 단위가 없는 칸은 없다.
        // ------------------------------------------------------------------------------
        /** @brief 시간 길이 칸의 값을 칸의 `Units` 로 센 수의 글로 씁니다. 정수면 소수점 없이 씁니다(`1500`). 시간 단위가 없으면 빈 글입니다. */
        [[nodiscard]] SW_API static string formatKeyUnitDuration( const PropertyInfo& prop, ObjectAddress instance );
        /** @brief 위 둘의 값 주소 판입니다 — @p value 는 칸의 시간 길이 값(optional 이면 원소) 자체의 주소입니다. 단위는 칸(@p prop)의 `Units` 입니다. */
        [[nodiscard]] SW_API static bool   readKeyUnitDuration( const PropertyInfo& prop, MutableValueAddress value, string_view numberText );
        [[nodiscard]] SW_API static string formatKeyUnitDuration( const PropertyInfo& prop, ValueAddress value );
        /**
         * @brief 프로퍼티 값 하나(그 프로퍼티 값 전부)를 바이너리 페이로드로 @p outBytes 끝에 덧붙입니다. 짝은 `applyPropertyBinary` 입니다. 비트필드는 `bool` 로 씁니다.
         * @details 태그 스트림 쓰기, 값 복사, 읽기 실패 되돌리기(`ObjectReadSession`)가 함께 쓴다. 비트필드 · 컨테이너 · 값 세 분기를 한 벌로 둔다.
         * @return 그 값이나 안의 값에 바이너리 · 열거형 · 구조체 · 텍스트 처리기가 없으면 false 이고, 그때 @p outBytes 는 쓰면 안 됩니다.
         */
        [[nodiscard]] SW_API static bool writePropertyBinary( const PropertyInfo& prop, ObjectAddress instance, vector<uint8>& outBytes, const SerializeContext& context );
        /**
         * @brief 바이너리 페이로드 하나(그 프로퍼티 값 전부)를 프로퍼티에 읽어 씁니다. 페이로드를 끝까지 읽어야 `Read` 입니다. @p instance 는 프로퍼티를 가진 객체의 주소입니다.
         * @details 바이트가 남으면 스트림이 이 필드를 다른 형태로 적은 것이다(`int32` 0 을 `vector<int32>` 로 읽으면 원소 수 0 으로 성공한다). 그래서 오프셋을
         *          부른 쪽에 돌려주지 않고 여기서 끝을 본다 — 태그 스트림, diff, 값 복사가 "읽힌 만큼" 받는 사본을 따로 두지 않게.
         *          실패하면 그 필드는 읽다 만 값일 수 있다(컨테이너 · 구조체는 원소와 필드를 채운 뒤 끝에서 실패한다). 실패한 뒤에도 이어 읽는 쪽은
         *          `ObjectReadSession` 으로 읽기 전 값을 담아 두고 실패하면 되돌린다.
         * @return `FieldFailed` 는 이 필드만의 실패이고, `ObjectRejected` 는 안쪽(구조체 칸, 컨테이너 원소인 구조체 · 컴포넌트)에 객체째 실패여야 할 것이 있었다는 뜻입니다.
         *         받는 쪽은 `default` 없는 `switch` 로 세 값을 다 다룹니다(`FieldReadResult`).
         */
        [[nodiscard]] SW_API static FieldReadResult applyPropertyBinary( const PropertyInfo& prop, MutableObjectAddress instance, const uint8* pPayload, size_t payloadSize,
                                                                         const SerializeContext& context, BinaryWireVersion wireVersion = kCurrentBinaryWireVersion );
        /**
         * @brief 이 프로퍼티의 값을 세 형식(XML, JSON, 바이너리)이 모두 실어 나를 수 있으면 true 입니다. 직렬화기의 분기와 같은 판정입니다.
         * @details 직렬화기는 다룰 줄 모르는 타입을 조용히 텍스트 `null`, 바이너리 0 바이트로 쓰고, 읽을 때는 그 필드가 기본값이 된다(저장한 줄 알았던
         *          값이 사라진다). 컨테이너는 원소와 키 타입을, 소유 포인터 원소는 런타임 팩토리를 믿는다. 모든 PROPERTY 를 이 함수로 훑는 테스트가 있다.
         */
        SW_API static bool canCarryProperty( const PropertyInfo& prop, const SerializeContext& context );
        /**
         * @brief 원소가 소유 포인터인 컨테이너(컴포넌트 목록)이면 true 입니다.
         * @details 값을 옮기면 원소 객체를 새로 만든다 — 값을 담아 두었다 되돌리는 쪽(읽기 실패 되돌리기 · 인스펙터 되돌리기)은 이 칸을 뺀다.
         */
        SW_API static bool isOwnedPointerContainer( const PropertyInfo& prop );
        /**
         * @brief 원소가 값 글 하나로 읽히는 시퀀스 칸(이름 · 태그 · 수 · 열거의 목록)이면 그 시퀀스입니다. 아니면 nullptr 입니다.
         * @details XML 속성의 한 줄 목록(`XMLFields`)과 `InstancedStruct` 의 글 형식이 같은 기준으로 목록 칸을 고릅니다.
         */
        [[nodiscard]] SW_API static const ISequenceContainerWrapper* findTextList( const PropertyInfo& prop, const SerializeContext& context );

        /**
         * @brief 객체 안 프로퍼티 값을 사람이 읽을 수 있는 텍스트로 씁니다(XML 속성 값과 같은 형태). 비트필드는 `true` 나 `false`, 컨테이너는 `[n]`(원소 수)입니다.
         *          optional 칸은 원소의 글이고, 비었으면 빈 글입니다(적을지는 `isOptionalEmpty` 로 고른다).
         *          시간 길이 칸은 칸의 `Units` 로 센 수입니다(`formatKeyUnitDuration`, 짝은 `applyPropertyText`).
         * @param instance 프로퍼티를 가진 객체의 주소입니다. 프로퍼티 오프셋(또는 접근자)으로 값을 찾습니다. 값 자체의 주소(`ValueAddress`)는 받지 않고 `formatValueText` 로 넘깁니다.
         */
        [[nodiscard]] SW_API static string formatPropertyText( const PropertyInfo& prop, ObjectAddress instance, const SerializeContext& context );

        /**
         * @brief 키(JSON 멤버 이름)와 같은 이름(`hashed_string::matchesWrittenName`, 대소문자 무시)의 프로퍼티 인덱스입니다. 없으면 비어 있습니다.
         * @details 지금 이름을 모두 본 뒤에 옛 이름(Alias)을 봅니다. 대소문자만 다른 키는 그 칸으로 읽고 경고를 남깁니다.
         */
        [[nodiscard]] static optional<uint32> findPropertyIndexByKey( PropertyListView listProp, string_view keyRaw );

        /**
         * @brief 이름 해시(바이너리 태그 · diff 항목)에 맞는 프로퍼티의 인덱스입니다. 없으면 비어 있습니다.
         * @details 모든 프로퍼티의 지금 이름을 먼저 보고, 없을 때만 옛 이름(`PROPERTY( Alias = … )`)을 봅니다. 그래서 정상 경로는 옛 이름을 보지 않고,
         *          지금 이름이 늘 옛 이름보다 먼저입니다. 바이너리 태그 스트림과 오브젝트 diff 가 함께 씁니다.
         */
        [[nodiscard]] static optional<uint32> findPropertyIndexByNameHash( PropertyListView listProp, uint32 nameHash );
        /**
         * @brief 위와 같되 @p expectedIndex(직전에 맞은 자리 + 1)를 먼저 봅니다 — 태그는 쓴 순서(= 선언 순서)로 오므로 보통 한 번 비교로 끝나고, 놓칠 때만 훑는다.
         * @details 훑기 두 번(지금 이름 · 옛 이름)이 필드마다라 형식 하나 읽기가 최악 n² 비교였다(언리얼 태그 프로퍼티 로드 · protobuf 생성 파서의 다음 필드 예측과 같은 자리).
         *          기대 자리는 지금 이름만 견준다 — 옛 이름은 지금 이름을 모두 본 뒤에만 보는 규칙이 그대로다.
         */
        [[nodiscard]] static optional<uint32> findPropertyIndexByNameHash( PropertyListView listProp, uint32 nameHash, uint32 expectedIndex );

        /**
         * @brief 이 문맥의 저장 목적에서 이 타입의 프로퍼티를 쓰고 읽는지 판정합니다. 세 형식(XML · JSON · 바이너리)과 diff 가 모두 이 함수를 지납니다.
         * @details 표는 `SerializePurpose` 설명에 있다. `NoSave` 는 어느 목적도 쓰지 않고, `RuntimeState` 는 저작(Authoring)만 쓰지 않으며,
         *          세이브(SaveGame)는 `SaveGame` 필드가 하나라도 있는 타입(옵트인)이면 그 필드만 쓴다. 읽을 때 이 함수가 false 인 필드는 지금 값 그대로 둔다.
         *          핸들은 대상의 고정 지역 id · 키 해시로 적혀(감사 A-2) 다른 실행의 세이브에서도 같은 대상을 찾는다 — 세이브에서 빼지 않는다.
         *          상태 바이트 뿌리 컴포넌트(`TypeDescFlag::StateBytesRoot`)의 `RuntimeState` 칸은 상태 바이트만 싣는다. 오브젝트 상태도 실으면 한 값을 두 곳이 읽고,
         *          오브젝트 상태 읽기는 컴포넌트가 상태 바이트를 열기(`DeferredStateRestore`) 전이라 초기화 전 값 형식(`LandRegistry`)의 코덱이 거절한다.
         * @param owner 프로퍼티를 가진 타입(상속 목록을 순회하는 그 타입). 옵트인 판정은 상속분까지 봅니다(`TypeInfo::hasSaveGameProperty`).
         */
        static bool shouldSerializeProperty( const TypeInfo& owner, const PropertyInfo& prop, const SerializeContext& context )
        {
            if ( prop._metadata->hasFlag( PropertyMetadataFlag::NoSave ) )
                return false;
            const bool bStateBytesOnly = prop._metadata->hasFlag( PropertyMetadataFlag::RuntimeState ) && owner.hasFlag( TypeDescFlag::StateBytesRoot );
            switch ( context.getPurpose() )
            {
                case SerializePurpose::Authoring:
                    return prop._metadata->isAuthored();
                case SerializePurpose::Snapshot:
                    return bStateBytesOnly == false;
                case SerializePurpose::SaveGame:
                    return bStateBytesOnly == false && ( prop._metadata->hasFlag( PropertyMetadataFlag::SaveGame ) || owner.hasSaveGameProperty() == false );
                case SerializePurpose::Count:
                    break;
            }
            return false;
        }

        /** @brief 칸이 목록 원소의 열쇠(`PROPERTY( InheritKey )`)이면 true 입니다. 글 목록 칸의 `InheritKey` 는 그 목록 안의 열쇠라 원소의 열쇠 칸이 아니다. */
        static bool isListKey( const PropertyInfo& prop )
        {
            return prop._bIsContainer == SW_FALSE && prop._metadata->hasFlag( PropertyMetadataFlag::InheritKey );
        }
        /** @brief 목록 원소 형식 @p elementType 의 열쇠 칸입니다. 없으면 nullptr 입니다. `_base` 합치기와 겹친 줄 검사(`XMLFields`)가 함께 쓴다. */
        [[nodiscard]] SW_API static const PropertyInfo* findListKey( const TypeInfo& elementType );

        /**
         * @brief 기본값을 빼는 쓰기(`SerializeWriteParams::withoutDefaults` · `PrefabOverrides::omitDefaultValues`)도 늘 쓰는 칸이면 true 입니다.
         * @details 필수 칸은 없으면 읽기 오류이고, 목록 원소의 열쇠 칸(`InheritKey`)은 `_base` 합치기가 글에서 찾는다. 접근자 칸은 다른 칸을 읽는 동안 값이 바뀔 수 있어, 빼면 다시 읽은 값이 기본값이라는 보장이 없다.
         */
        static bool isAlwaysWritten( const PropertyInfo& prop )
        {
            return isListKey( prop ) || prop.hasValueAccessor() || prop._metadata->hasFlag( PropertyMetadataFlag::Required );
        }

        /**
         * @brief 읽는 파일에 이 필드가 있으면 로드 오류인지 판정합니다. 저작 읽기(Authoring)의 `RuntimeState` 필드입니다.
         * @details 조용히 건너뛰면 저작 파일에 섞인 런타임 상태가 다음 저장까지 남아 있는 것처럼 보인다. 옛 데이터는 다시 쓴다(옛 형식 리더를 두지 않는다).
         *          부르는 쪽은 `reportForbiddenProperty` 로 이름을 남기고 읽기를 실패로 끝낸다.
         */
        static bool isForbiddenInFile( const PropertyInfo& prop, const SerializeContext& context )
        {
            return context.getPurpose() == SerializePurpose::Authoring && prop._metadata->hasFlag( PropertyMetadataFlag::NoSave ) == false && prop._metadata->hasFlag( PropertyMetadataFlag::RuntimeState );
        }

        /** @brief 저작 파일에 있으면 안 되는 필드(`isForbiddenInFile`)를 타입과 필드 이름으로 오류 로그에 남깁니다. */
        SW_API static void reportForbiddenProperty( const TypeInfo& owner, const PropertyInfo& prop );

    private:
        struct FieldOps; ///< 칸 갈래(`PropertyFieldCategory`)마다의 줄 표(.cpp)

        /** @brief 수 글 @p numberText 를 칸의 `Units` 로 읽어 시간 길이 칸에 씁니다. 수가 아니거나 범위 밖이면 false 이고 값은 그대로입니다. */
        [[nodiscard]] SW_API static bool readKeyUnitDuration( const PropertyInfo& prop, MutableObjectAddress instance, string_view numberText );
    };

    /**
     * @class PropertyValueComparer
     * @brief 칸 하나의 비교 준비입니다. 처리기 · 형식을 한 번 골라 두고 인스턴스 쌍을 여러 번 견줍니다. 값 칸은 만들 때, 시퀀스 원소는 처음 있을 때 고른다(그래서 한 스레드에서만 씁니다).
     * @details 답은 `PropertySerializer::isPropertyValueEqual` 과 같다(그 함수가 이것을 쓴다). 문맥의 처리기 주소를 들기 때문에 한 번의 작업 안에서만 쓰고 저장하지 않는다
     *          (모듈을 다시 올리면 처리기와 타입이 바뀐다).
     */
    class SW_API PropertyValueComparer
    {
    public:
        PropertyValueComparer( const PropertyInfo& prop, const SerializeContext& context );
        /** @brief 두 주소는 프로퍼티를 가진 객체의 주소입니다. */
        bool isEqual( ObjectAddress instanceA, ObjectAddress instanceB ) const;

    private:
        /** @brief 값 형식 하나를 견주는 데 필요한, 미리 고른 것들입니다. */
        struct ValuePlan
        {
            ValueSerializer::ValueCodecs                 _codecs{};
            const ReflectValueBinding*                   _pBinding{ nullptr };
            const SerializeContext::BinaryWriteFunction* _pBinaryWriter{ nullptr };
            const EnumInfo*                              _pEnum{ nullptr };      ///< 바이너리 처리기가 없을 때만
            const TypeInfo*                              _pStruct{ nullptr };    ///< 바이너리 처리기 · 열거형이 없을 때만
            const SerializeContext::TextEqualFunction*   _pTextEqual{ nullptr }; ///< 바이트가 글 처리기의 글일 때만
        };

        ValuePlan makePlan( const hashed_string& typeName, const ReflectValueBinding* pBinding ) const;
        bool      isValueEqual( ValueAddress a, ValueAddress b, const ValuePlan& plan ) const;
        bool      isContainerEqual( ValueAddress a, ValueAddress b ) const;

    private:
        const PropertyInfo&              _prop;
        const SerializeContext&          _context;
        const ISequenceContainerWrapper* _pSequence;     ///< 원소마다 견주는 컨테이너. 아니면 nullptr
        mutable ValuePlan                _value;         ///< 값 칸, 또는 `_pSequence` 의 원소
        mutable uint8                    _bValuePlanned; ///< `_pSequence` 의 원소 계획을 골랐다
    };
} // namespace sw
