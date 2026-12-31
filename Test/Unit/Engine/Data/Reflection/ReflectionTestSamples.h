/**
 * @file ReflectionTestSamples.h
 * @brief 리플렉션 단위 테스트(`Test/Unit/Engine/Data/Reflection`)가 쓰는 반사 타입입니다 — 코드젠을 거쳐 Engine 모듈에 오른다.
 * @details 개발 구성만 코드젠한다(배포 구성은 `Test/` 의 반사 헤더를 훑지 않는다 — cmake/Modules/Build/ReflectionCodeGen.cmake). 컴포넌트가 아닌 값 타입만 둔다
 *          (컴포넌트는 "Add Component" 메뉴에 오르고, 이 층(1)은 컴포넌트 모델(5)을 include 하지 못한다).
 */
#pragma once
#include "Core/Time/Duration.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/EnumArray.h"
#include "Core/Container/array.h"
#include "Core/Container/map.h"
#include "Core/Container/set.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Hash/Hash.h"
#include "Core/Math/MatrixMath.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/StringUtil.h"

#include "Engine/Base/EngineMinimal.h"
#include "Engine/Data/Serialization/JSON/RawJSONText.h"
#include "Engine/Data/Serialization/Serializer/ReflectedAny.h"
#include "Engine/Data/Serialization/Serializer/SecretText.h"
#include "Engine/Data/Serialization/XML/NamedText.h"

#include "Foundation/Reflection/ReflectionFwd.h"
#include "Foundation/Reflection/ReflectionMacros.h"
#include "Foundation/Reflection/ReflectionValidation.h"

namespace sw
{
    /** @brief 이름으로 부르기 · 문서 · 열거형 인자 샘플의 상태입니다. 타입 별칭 · 열거자 별칭(옛 이름 읽기)도 이 타입으로 본다. */
    ENUM( Alias = LegacySampleStatus, ValueAlias = "OldIdle:Idle, OldMoving:Moving" )
    enum class SampleStatus : uint8
    {
        Idle,
        Moving,
        Attacking,
    };

    /** @brief 열거자마다 값을 드는 샘플입니다(`ReflectionEnumInfoTest`). 형식은 열거 뒤에 선언한다. */
    ENUM( Data = "SampleTraits" )
    enum class SampleTraitType : uint8
    {
        Light ENUMERATOR( Data = { 1, "a, b" } ) = 0,
        Heavy ENUMERATOR( Data = { 7, "c" } ),
        Count,
    };

    /** @brief `SampleTraitType` 의 값입니다. */
    struct SampleTraits
    {
        int32       _weight;
        const utf8* _pText;
    };

    /** @brief 이름 표 조회 샘플입니다(`ReflectionEnumInfoTest`). 옛 테스트는 손으로 등록했다 — 지금은 코드젠이 등록한다. */
    ENUM()
    enum class DummyType : int64
    {
        None  = 0,
        TypeA = 1,
        TypeB = 2,
    };

    /** @brief 넓은(int64) 비트플래그 샘플입니다(`ReflectionEnumBitFlagTest`). */
    ENUM( Flags )
    enum class DummyBitFlag : int64
    {
        None    = 0,
        OptionA = 1,
        OptionB = 2,
        OptionC = 4,
    };

    /** @brief 좁은(uint8) 비트플래그 샘플입니다 — 코드젠 연산자와 `EnumUtil` 이 함께 도는지 본다(`ReflectionEnumFlagTest`). */
    ENUM( Flags )
    enum class TestFlag : uint8
    {
        None    = 0,
        Read    = 1,
        Write   = 2,
        Execute = 4,
    };

    /** @brief 부호 없는 1 바이트의 높은 비트입니다. 코드젠이 부호 있게 적으면 0x80 이 -128 이 된다. */
    ENUM()
    enum class TestHighBitEnum : uint8
    {
        Low  = 1,
        High = 0x80,
        Max  = 0xFF,
    };

    /** @brief 부호 있는 1 바이트의 음수입니다. 읽기가 0 확장하면 -1 이 255 가 된다. */
    ENUM()
    enum class TestSignedNarrowEnum : int8
    {
        Negative = -1,
        Zero     = 0,
        Positive = 1,
    };

    /** @brief uint8 폭 enum 입니다 — 역직렬화가 실제 크기만큼만 써야 인접 필드가 깨지지 않는다. */
    ENUM()
    enum class NarrowEnum : uint8
    {
        Zero = 0,
        One  = 1,
        Two  = 2,
    };

    /** @brief 끝 열거자 `Count` 가 `ENUM( Count = … )` 없이 개수 표식이 되는지 본다 — 열거자 목록 · 인덱스 목록에서 빠진다(`ReflectionEnumInfoTest`). */
    ENUM()
    enum class TestTrailingCountEnum : uint8
    {
        Alpha,
        Beta,
        Gamma,
        Count
    };

    /** @brief 조합 열거자가 있는 비트플래그입니다 — 글은 단일 비트 이름만 쓰고, 단일 비트 이름이 없는 비트만 조합 이름으로 적는다(`ReflectionEnumBitFlagTest`). */
    ENUM( Flags )
    enum class TestCompositeFlag : uint8
    {
        None  = 0,
        Red   = 0x01,
        Green = 0x02,
        Blue  = 0x04,
        Cyan  = 0x06,
        All   = 0x07,
        Pair  = 0x30,
    };

    /** @brief `NarrowEnum` 뒤에 반사하지 않는 1 바이트 필드를 두어 enum 읽기의 초과 기록을 잡는다. */
    REFLECT()
    struct NarrowEnumHost
    {
        REFLECT_BODY();

        PROPERTY()
        NarrowEnum _mode{ NarrowEnum::Zero };

        uint8 _guard{ 0xAB };
        uint8 _guard2{ 0xCD };
        uint8 _guard3{ 0xEF };
    };

    /** @brief 역할 플래그 · 검증 함수가 하나도 없는 평범한 샘플입니다. */
    REFLECT()
    struct SampleTestSubject
    {
        REFLECT_BODY();

        PROPERTY()
        int32 _hp = 100;

        PROPERTY()
        string _name = "Hero";

        /** @brief HP 에서 피해량을 뺍니다. */
        FUNCTION()
        void takeDamage( int32 damage ) { _hp -= damage; }

        /** @brief 지금 HP 입니다. */
        FUNCTION()
        int32 getHp() const { return _hp; }
    };

    /** @brief 이름으로 부르기 · 기본 인자 · 이벤트 샘플입니다(`ReflectionInvokeTest` · `ReflectionDocWriterTest`). */
    REFLECT()
    struct SW_API InvokeDemoSubject
    {
        REFLECT_BODY();

        PROPERTY()
        int32 _hp = 100;

        PROPERTY()
        SampleStatus _status = SampleStatus::Idle;

        PROPERTY()
        int32 _lastReported = 0;

        PROPERTY( Category = "Events", Tooltip = "HP changed" )
        MulticastDelegate<void( int32 newHp, const string& reason )> _onHpChanged;

        PROPERTY()
        MulticastDelegate<void()> _onDied;

        /** @brief 회복량에 배율을 곱해 더하고 지금 HP 를 돌려줍니다. */
        FUNCTION()
        int32 heal( int32 amount, float32 multiplier = 1.5f )
        {
            _hp += static_cast<int32>( static_cast<float32>( amount ) * multiplier );
            return _hp;
        }

        /** @brief 상태를 바꿉니다. 인자를 빼면 Moving 입니다. */
        FUNCTION()
        void setStatus( SampleStatus status = SampleStatus::Moving ) { _status = status; }

        /** @brief `접두어:HP` 글을 돌려줍니다. */
        FUNCTION()
        string describe( const string& prefix = "hp" ) const
        {
            StringBuilder<constant::buffer::kMax64> text;
            text.appendFormat( "%#:%#", prefix, _hp );
            return text.toString();
        }

        /** @brief 이벤트에 묶이는 받는 쪽입니다. */
        FUNCTION()
        void reportHp( int32 value ) { _lastReported = value; }

        /** @brief `인사:이름` 글을 돌려줍니다. 글 뷰 인자는 인자 변환이 담은 글을 가리킨다. */
        FUNCTION()
        string formatName( string_view name = "you" ) const
        {
            StringBuilder<constant::buffer::kMax64> text;
            text.appendFormat( "hi:%#", name );
            return text.toString();
        }

        /** @brief 회복 끝을 받습니다. 반사 인자로 만들 수 없어 기본값이 있으면 반사 호출에서 빠진다. */
        using HealedFunction = Delegate<void( int32 hp )>;

        /** @brief 회복량을 더하고, @p onHealed 가 묶였으면 지금 HP 로 부릅니다. */
        FUNCTION()
        int32 healThen( int32 amount, const HealedFunction& onHealed = {} )
        {
            _hp += amount;
            if ( onHealed.isBound() )
                onHealed( _hp );
            return _hp;
        }
    };

    /** @brief 역할 플래그(복제 · 세이브 · 보간) 샘플입니다(`ReflectionPropertyRoleTest`). */
    REFLECT()
    struct PropertyRoleSubject
    {
        REFLECT_BODY();

        PROPERTY( RepNotify = onHealthReplicated )
        int32 _health = 100;

        PROPERTY( Replicated, RepNotify = onTeamReplicated )
        int32 _team = 0;

        PROPERTY( SaveGame )
        int32 _gold = 0;

        PROPERTY( SaveGame )
        string _heroName = "nobody";

        /** @brief 세이브 대상이 아니다 — 세이브 읽기는 이 값을 덮지도 기본값으로 되돌리지도 않는다. */
        PROPERTY()
        int32 _sessionScore = 7;

        PROPERTY( Interp )
        float32 _opacity = 1.0f;

        PROPERTY( Interp )
        float3 _offset{};

        /** @brief 직렬화기는 quaternion 을 싣지 않는다 — 런타임에 섞기만 하는 값이다. */
        PROPERTY( Interp, NoSave )
        quaternion _rotation = quaternion::Identity;

        PROPERTY( Interp )
        int32 _step = 0;

        PROPERTY()
        float32 _volume = 0.5f;

        int32 _oldHealthSeen   = -1;
        int32 _teamNotifyCount = 0;

        /** @brief 체력이 복제로 바뀐 뒤 불립니다. 이전 값을 받습니다. */
        void onHealthReplicated( const int32& oldHealth ) { _oldHealthSeen = oldHealth; }

        /** @brief 팀이 복제로 바뀐 뒤 불립니다. */
        void onTeamReplicated() { ++_teamNotifyCount; }
    };

    /**
     * @brief 저장 목적 표의 네 행(플래그 없음 · NoSave · RuntimeState · SaveGame 과 RuntimeState)을 가진 옵트인 세이브 샘플입니다(`ReflectionPurposeTest`).
     * @details `NoSave` 하나만 적으면 리플렉션 칸이 되지 않아 직렬화기가 건너뛰는 길을 지나지 않는다 — 칸으로 남게 `Inspector = Hidden` 을 함께 적는다.
     */
    REFLECT()
    struct PurposeOptInSample
    {
        REFLECT_BODY();

        PROPERTY()
        int32 _plain = 0;

        PROPERTY( NoSave, Inspector = Hidden )
        int32 _transient = 0;

        PROPERTY( RuntimeState )
        int32 _runtime = 0;

        PROPERTY( SaveGame )
        int32 _saved = 0;

        PROPERTY( RuntimeState, SaveGame )
        int32 _savedRuntime = 0;
    };

    /** @brief `SaveGame` 필드가 없는(옵트인이 아닌) 저장 목적 샘플입니다 — 세이브는 NoSave 밖을 모두 씁니다(`ReflectionPurposeTest`). */
    REFLECT()
    struct PurposePlainSample
    {
        REFLECT_BODY();

        PROPERTY()
        int32 _plain = 0;

        PROPERTY( NoSave, Inspector = Hidden )
        int32 _transient = 0;

        PROPERTY( RuntimeState )
        int32 _runtime = 0;
    };

    /** @brief 원소가 `PurposePlainSample` 인 목록을 든 샘플입니다 — 원소 안의 RuntimeState 필드가 바깥 읽기에 어떻게 올라오는지 봅니다(`ReflectionPurposeTest`). */
    REFLECT()
    struct PurposeListHolder
    {
        REFLECT_BODY();

        PROPERTY()
        vector<PurposePlainSample> _listSample;

        PROPERTY()
        int32 _after = 0; ///< 목록 뒤의 칸 — 목록을 읽다 어긋나면 여기가 틀린다
    };

    /** @brief 표시 메타 샘플의 모드입니다. */
    ENUM()
    enum class DisplayMetaMode : uint8
    {
        Off,
        Orbit,
        Follow,
    };

    /**
     * @brief 표시 메타(EditCondition · 단위 · 슬라이더 범위 · HDR 색 · 여러 줄 · 파일 필터 · C 고정 배열) 샘플입니다(`ReflectionDisplayMetaTest`).
     * @details 편집 조건 판정은 편집기 단위 테스트가 본다 — 그래서 내보낸다(편집기 모듈이 `StaticType()` 을 부른다).
     */
    REFLECT()
    struct SW_API DisplayMetaSubject
    {
        REFLECT_BODY();

        PROPERTY()
        bool _bEnabled = SW_FALSE;

        PROPERTY()
        DisplayMetaMode _mode = DisplayMetaMode::Off;

        PROPERTY( EditCondition = "_bEnabled" )
        float32 _speed = 1.0f;

        PROPERTY( VisibleCondition = "!_bEnabled" )
        int32 _fallback = 0;

        PROPERTY( EditCondition = "_mode == Orbit" )
        float32 _orbitRadius = 5.0f;

        PROPERTY( EditCondition = "_mode != DisplayMetaMode::Off" )
        float32 _blend = 0.5f;

        PROPERTY( Units = cm, Min = 0, Max = 1000, UIMin = 50, UIMax = 250 )
        float32 _height = 180.0f;

        PROPERTY( ColorHDR )
        float3 _emissive{};

        PROPERTY( Multiline )
        string _notes;

        PROPERTY( FileFilter = "*.png;*.dds" )
        string _texture;

        PROPERTY()
        int32 _arrSlot[3] = { 1, 2, 3 };

        PROPERTY()
        float3 _arrPoint[2]{};

        PROPERTY()
        int32 _after = 0; ///< 배열 뒤의 칸 — 배열을 읽다 스트림이 어긋나면 여기가 틀린다
    };

    /** @brief 검증 샘플 — 값으로 들리는 구조체입니다(`ReflectionValidationTest`). 검증은 테스트가 데이터 검증 목록(`DataValidator`)에 올린다. */
    REFLECT()
    struct ValidatedPart
    {
        REFLECT_BODY();

        PROPERTY()
        float32 _weight = 1.0f;

        /** @brief 무게는 음수가 아니다. */
        static void validateWeight( const void* pInstance, ValidationContext& context )
        {
            if ( static_cast<const ValidatedPart*>( pInstance )->_weight < 0.0f )
                context.addError( "weight is negative" );
        }
    };

    /** @brief 검증 샘플 — 프로퍼티 검증 · 값 구조체 · 그 시퀀스입니다(`ReflectionValidationTest`). 읽기 검사는 `ValidatedRecord` 가 든다. */
    REFLECT()
    struct ValidatedSubject
    {
        REFLECT_BODY();

        PROPERTY()
        string _name = "ok";

        PROPERTY()
        int32 _min = 0;

        PROPERTY()
        int32 _max = 10;

        PROPERTY()
        ValidatedPart _part;

        PROPERTY()
        vector<ValidatedPart> _listPart;

        /** @brief 이름은 비지 않는다(경고). */
        static void validateName( const void* pInstance, ValidationContext& context )
        {
            if ( static_cast<const ValidatedSubject*>( pInstance )->_name.empty() )
                context.addWarning( "name is empty" );
        }

        /** @brief 아래 경계가 위 경계를 넘지 않는다. */
        static void validateRange( const void* pInstance, ValidationContext& context )
        {
            const ValidatedSubject& subject = *static_cast<const ValidatedSubject*>( pInstance );
            if ( subject._max < subject._min )
                context.addError( "min is greater than max" );
        }
    };

    /** @brief 검증 샘플 — 자기 검증 없이 값 구조체(`ValidatedPart`)만 든다. 값 멤버에만 올라온 검증도 돌아야 한다(`ReflectionValidationTest`). */
    REFLECT()
    struct ValidatedPartHolder
    {
        REFLECT_BODY();

        PROPERTY()
        ValidatedPart _part;
    };

    /** @brief 검증 함수는 상속된다 — 이 타입은 자기 것이 없어도 기반의 것이 돈다. */
    REFLECT()
    struct ValidatedChildSubject : public ValidatedSubject
    {
        REFLECT_BODY();

        PROPERTY()
        int32 _extra = 0;
    };

    /** @brief 읽기 검사(`REFLECT( ReadValidate )`) 샘플입니다(`ReflectionValidationTest`). 배포에서도 도는 검사다. */
    REFLECT( ReadValidate = validateLimit )
    struct ValidatedRecord
    {
        REFLECT_BODY();

        PROPERTY()
        int32 _count = 0;

        PROPERTY()
        int32 _limit = 4;

        /** @brief 개수가 상한을 넘지 않는다. */
        void validateLimit( ValidationContext& context ) const
        {
            if ( _count > _limit )
                context.addError( "count is over the limit" );
        }
    };

    /** @brief 읽기 검사도 상속된다. */
    REFLECT()
    struct ValidatedRecordChild : public ValidatedRecord
    {
        REFLECT_BODY();
    };

    /** @brief 값 하나로 싣는 형식(`REFLECT( Value )`)입니다. 칸이 없으므로 구조체로 풀면 저장 글이 비고 해시에서 빠진다. 저장 글 `7` 과 사람용 글 `#7` 이 다르다. */
    REFLECT( Value )
    struct ValueTypeSubject
    {
        REFLECT_BODY();

        int32 _number = 0;

        string toText() const { return to_string( _number ); }
        bool   assign( const string_view text ) { return StringUtil::parseInt( text, _number ); }
        string toString() const
        {
            string text = "#";
            text += to_string( _number );
            return text;
        }
        void hashState( Hasher& inoutHasher, const StateHashContextBase& ) const { inoutHasher.add( _number ); }
        bool operator==( const ValueTypeSubject& other ) const { return _number == other._number; }
    };

    /** @brief 부모 사슬 · `isDerivedFrom` 샘플의 바탕입니다(`ReflectionTypeInfoTest`). 옛 테스트는 손으로 등록했다 — 지금은 코드젠이 등록한다. */
    REFLECT()
    struct DummyBase
    {
        REFLECT_BODY();
    };

    /** @brief 프로퍼티 셋을 가진 `DummyBase` 의 자식입니다(`ReflectionTypeInfoTest` · `ReflectionPropertyInfoTest`). */
    REFLECT()
    struct DummySubject : public DummyBase
    {
        REFLECT_BODY();

        PROPERTY()
        int32 _hp{ 0 };

        PROPERTY()
        string _name = "";

        PROPERTY()
        float32 _speed{ 0.0f };
    };

    /** @brief 스칼라 · 비트플래그 · 시퀀스 · 맵을 고루 가진 직렬화 샘플입니다. */
    REFLECT()
    struct ComplexData
    {
        REFLECT_BODY();

        PROPERTY()
        int32 _id = 101;

        PROPERTY()
        string _title = "HeroData";

        PROPERTY()
        DummyBitFlag _flags = static_cast<DummyBitFlag>( static_cast<int64>( DummyBitFlag::OptionA ) | static_cast<int64>( DummyBitFlag::OptionC ) );

        PROPERTY()
        vector<int32> _listScore;

        PROPERTY()
        map<string, int32> _mapStat;
    };

    /** @brief 같은 잎 이름(`Type`)의 클래스 안 열거를 가진 두 형식 가운데 하나입니다(`ReflectionEnumInfoTest`). 열거자 이름 · 값을 서로 다르게 둔다. */
    REFLECT()
    struct NestedTypeLight
    {
        REFLECT_BODY();

        ENUM()
        enum class Type : uint8
        {
            Off,
            Red,
            Green,
        };

        PROPERTY()
        Type _type = Type::Off;

        PROPERTY()
        vector<Type> _listType;

        PROPERTY()
        map<Type, int32> _mapTypeCount;

        /** @brief 생성 코드의 인자 형식 이름도 컴파일되는지 봅니다. */
        FUNCTION()
        void setType( Type type ) { _type = type; }
    };

    /** @brief `NestedTypeLight` 의 짝입니다. */
    REFLECT()
    struct NestedTypeDoor
    {
        REFLECT_BODY();

        ENUM()
        enum class Type : uint8
        {
            Shut = 4,
            Open = 9,
        };

        PROPERTY()
        Type _type = Type::Shut;

        PROPERTY()
        vector<Type> _listType;
    };

    /** @brief 메타(`Meta = "…"`)가 붙은 열거형입니다(`ReflectionMetadataTest`). */
    ENUM( Meta = "Doc=EnumForTesting, Version=2" )
    enum class TestMetaEnum : uint32
    {
        First ENUMERATOR( DisplayName = "First Choice", Tooltip = "The first one", Meta = "Icon=One", Color = "Signal.Error", Unit = "B/s" ) = 0,
        Second                                                                                                                               = 1,
        Legacy ENUMERATOR( Hidden )                                                                                                          = 2,
    };

    /** @brief 프로퍼티 별칭(옛 키 읽기)과 필드 순서 바뀜 샘플입니다. */
    REFLECT()
    struct AliasAndReorderTestSubject
    {
        REFLECT_BODY();

        PROPERTY( Alias = "hp, HitPoints" )
        int32 _currentHp = 100;

        PROPERTY()
        int32 _score = 50;
    };

    /** @brief 타입 개명 호환 — 옛 정규 이름 `sw::LegacyRenameSubject` 로 `findType` 한다. 지운 필드 · 타입 이름을 생성 코드가 실제로 싣는지도 이 타입으로 본다. */
    REFLECT( Alias = LegacyRenameSubject, RemovedField = "_mana, _stamina", RemovedType = "sw::RemovedRenameSubject" )
    struct RenameCompatSubject
    {
        REFLECT_BODY();

        PROPERTY()
        int32 _hp = 100;
    };

    /** @brief 중첩 컨테이너의 원소 구조체입니다. */
    REFLECT()
    struct NestedInner
    {
        REFLECT_BODY();

        PROPERTY()
        int32 _x{ 0 };
    };

    /** @brief 중첩 컨테이너(시퀀스의 시퀀스 · 맵의 시퀀스 · 맵의 맵 · 구조체 원소) 샘플입니다. */
    REFLECT()
    struct NestedContainerSubject
    {
        REFLECT_BODY();

        PROPERTY()
        vector<vector<int32>> _grid;

        PROPERTY()
        map<string, vector<float32>> _mapNamedRow;

        /** @brief 중첩 맵: map<K, map<K, V>>. */
        PROPERTY()
        map<string, map<string, int32>> _mapNested;

        /** @brief 구조체 원소 시퀀스. */
        PROPERTY()
        vector<NestedInner> _listInner;

        /** @brief 맵 값이 구조체인 경우. */
        PROPERTY()
        map<string, NestedInner> _mapInner;

        PROPERTY()
        NestedInner _inner;
    };

    /** @brief RPC 함수 샘플입니다. */
    REFLECT()
    struct RPCDemoSubject
    {
        REFLECT_BODY();

        PROPERTY()
        int32 _hp = 100;

        /** @brief HP 에서 피해량을 뺍니다(RPC 데모). */
        FUNCTION( Server, Reliable, Category = "Combat", DisplayName = "Apply Damage", Tooltip = "Subtracts amount from HP" )
        void applyDamage( int32 amount ) { _hp -= amount; }
    };

    /** @brief 언리얼 UCLASS(Abstract) 꼴 — 등록되지만 만들 수 없습니다. */
    REFLECT( Abstract )
    struct AbstractDemoBase
    {
        REFLECT_BODY();

        PROPERTY()
        int32 _baseValue{ 1 };

        /** @brief 가상 소멸자. */
        virtual ~AbstractDemoBase() = default;
        /** @brief 추상 틱 훅. */
        virtual void updateAbstract() = 0;
    };

    /** @brief BlueprintFunctionLibrary 꼴의 static 도우미입니다. */
    REFLECT( Static )
    struct StaticDemoLibrary
    {
        REFLECT_BODY();

        /** @brief value * 2 를 돌려줍니다. */
        FUNCTION( Category = "Math", DisplayName = "Double Int", Tooltip = "Returns value * 2" )
        static int32 doubleInt( int32 value ) { return value * 2; }
    };

    /** @brief `ReflectedAny` 다형 칸에 담기는 값입니다. */
    REFLECT()
    struct PolyPayloadA
    {
        REFLECT_BODY();

        PROPERTY()
        int32 _a{ 1 };
    };

    /** @brief 글 · 다형 값 프로퍼티 샘플입니다. */
    REFLECT()
    struct AnyValueSubject
    {
        REFLECT_BODY();

        PROPERTY()
        string _albedo;

        PROPERTY()
        ReflectedAny _payload;
    };

    /**
     * @brief `Abstract = true` — 단독 토큰이 아니라 대입 꼴로 적은 표본입니다.
     * @details 플래그 줄(`PredefinedAnnotationField.xxx` 의 Flag)은 단독 토큰과 `X = true` 를 둘 다 받아야 합니다 — 한쪽만 받으면 이 꼴이 버려집니다.
     */
    REFLECT( Abstract = true )
    struct AssignedAbstractBase
    {
        REFLECT_BODY();

        PROPERTY()
        int32 _baseValue{ 1 };

        /** @brief 가상 소멸자. */
        virtual ~AssignedAbstractBase() = default;
        /** @brief 추상 훅. */
        virtual void updateAssigned() = 0;
    };

    /** @brief `Static = true` 대입 꼴 표본입니다. */
    REFLECT( Static = true )
    struct AssignedStaticLibrary
    {
        REFLECT_BODY();

        /** @brief value + 1 을 돌려줍니다. */
        FUNCTION()
        static int32 increment( int32 value ) { return value + 1; }
    };

    /** @brief 프로퍼티 · 함수 플래그를 모두 `X = true` 로 적은 표본입니다. */
    REFLECT()
    struct AssignedFlagSubject
    {
        REFLECT_BODY();

        /** @brief 플래그 키는 대입 꼴(`ReadOnly = true`)도 받아야 합니다 — 단독 토큰으로만 받으면 이 꼴이 버려집니다. */
        PROPERTY( ReadOnly = true )
        string _albedo;

        PROPERTY( NoSave = true )
        ReflectedAny _payload;

        PROPERTY()
        int32 _tag{ 0 };

        /** @brief 플래그만 보는 RPC 표본입니다. */
        FUNCTION( Server, Reliable = true, Validate = true )
        void ping( int32 value ) { _tag = value; }
    };

    /** @brief 명시적 생성자 — 코드젠이 `$ctor` / `$ctor(int32)` 를 낸다. */
    REFLECT()
    struct CtorDemoSubject
    {
        REFLECT_BODY();

        PROPERTY()
        int32 _value = -1;

        /** @brief `_value` 를 0 으로 두는 기본 생성자. */
        CtorDemoSubject()
            : _value{ 0 }
        {
        }

        /** @brief `_value` 를 인자로 초기화합니다. */
        explicit CtorDemoSubject( int32 value )
            : _value{ value }
        {
        }
    };

    /** @brief 코드젠이 내는 PROPERTY 어노테이션 메타 샘플입니다. */
    REFLECT()
    struct MetadataDemoSubject
    {
        REFLECT_BODY();

        PROPERTY( Category = "Stats", DisplayName = "Hit Points", Tooltip = "Current HP", ReadOnly )
        int32 _hp = 10;
    };

    /** @brief 비트필드(uint8 : 1) 샘플입니다. */
    REFLECT()
    struct BitfieldTestSubject
    {
        REFLECT_BODY();

        PROPERTY( Category = "Flags" )
        uint8 _bActive : 1;

        PROPERTY( Category = "Flags" )
        uint8 _bInvulnerable : 1;

        PROPERTY( Category = "Flags" )
        uint8                  _bCanJump : 1;
        [[maybe_unused]] uint8 _reserved : 5;

        PROPERTY()
        int32 _score{ 100 };

        BitfieldTestSubject()
            : _bActive{ SW_FALSE }
            , _bInvulnerable{ SW_FALSE }
            , _bCanJump{ SW_FALSE }
            , _reserved{ 0 }
        {
        }
    };

    /** @brief uint16 · uint32 · uint64 비트필드 플래그(: 1) 샘플입니다. */
    REFLECT()
    struct WideBitfieldTestSubject
    {
        REFLECT_BODY();

        PROPERTY( Category = "Flags16" )
        uint16 _bFlag16_A : 1;

        PROPERTY( Category = "Flags16" )
        uint16                  _bFlag16_B  : 1;
        [[maybe_unused]] uint16 _reserved16 : 14;
        [[maybe_unused]] uint16 _pad16;

        PROPERTY( Category = "Flags32" )
        uint32 _bFlag32_A : 1;

        PROPERTY( Category = "Flags32" )
        uint32                  _bFlag32_B  : 1;
        [[maybe_unused]] uint32 _reserved32 : 30;
        [[maybe_unused]] uint32 _pad32;

        PROPERTY( Category = "Flags64" )
        uint64 _bFlag64_A : 1;

        PROPERTY( Category = "Flags64" )
        uint64                  _bFlag64_B  : 1;
        [[maybe_unused]] uint64 _reserved64 : 62;

        WideBitfieldTestSubject()
            : _bFlag16_A{ SW_FALSE }
            , _bFlag16_B{ SW_FALSE }
            , _reserved16{ 0 }
            , _pad16{ 0 }
            , _bFlag32_A{ SW_FALSE }
            , _bFlag32_B{ SW_FALSE }
            , _reserved32{ 0 }
            , _pad32{ 0 }
            , _bFlag64_A{ SW_FALSE }
            , _bFlag64_B{ SW_FALSE }
            , _reserved64{ 0 }
        {
        }
    };

    namespace InnerNamespaceForTest
    {
        /** @brief 이름공간 안의 바깥 구조체 · 안쪽 구조체 · 안쪽 클래스 · 안쪽 열거형 샘플입니다(`ReflectionInnerTypesTest`). */
        REFLECT()
        struct OuterStruct
        {
            REFLECT_BODY();

            PROPERTY()
            int32 _outerValue = 42;

            /** @brief 안쪽 구조체입니다. */
            REFLECT()
            struct InnerStruct
            {
                REFLECT_BODY();

                PROPERTY()
                string _innerData = "NestedData";

                PROPERTY()
                float32 _score = 3.14f;
            };

            /** @brief 안쪽 클래스입니다. */
            REFLECT()
            class InnerClass
            {
            public:
                REFLECT_BODY();

                PROPERTY()
                int64 _id = 999;
            };

            // 비트플래그는 말해야 한다 — 값이 1·2·4 라는 이유로 자동 감지하지 않는다. 중첩 열거형이라 비트 연산자는 코드젠되지 않는다(전방 선언 불가).
            ENUM( Flags )
            enum class InnerEnum : uint32
            {
                OptionA = 1,
                OptionB = 2,
                OptionC = 4,
            };
        };

        /** @brief 바깥 형식만 쓰는 private 중첩 구조체 · 열거형 샘플입니다 — 생성 등록기가 바깥의 `REFLECT_BODY()` friend 로 닿는다(`ReflectionInnerTypesTest`). */
        REFLECT()
        class HiddenNestedOwner
        {
        public:
            REFLECT_BODY();

        private:
            ENUM()
            enum class HiddenNestedMode : uint8
            {
                Idle = 0,
                Busy
            };

            REFLECT()
            struct HiddenNestedRecord
            {
                REFLECT_BODY();

                PROPERTY()
                int32 _count = 7;
                PROPERTY()
                HiddenNestedMode _mode = HiddenNestedMode::Busy;
            };

            PROPERTY()
            HiddenNestedRecord _record{};
        };
    } // namespace InnerNamespaceForTest

    /** @brief 반사하지 않는 클래스의 private 열거 샘플입니다 — 생성 코드가 friend 없이 받아 온다(`ReflectionEnumInfoTest`). 음수 값으로 부호를 본다. */
    class HiddenTypeOwner
    {
    public:
        /** @brief 음수 열거자의 등록 이름입니다. */
        static const utf8* getColdName();
        /** @brief 양수 열거자가 이름에서 값으로 돌아오는지 봅니다. */
        static bool isHotParsed();

    private:
        ENUM()
        enum class Heat : int16
        {
            Cold = -3,
            Hot  = 40,
        };
    };

    /** @brief 직렬화가 덜 다루던 컨테이너 모양 — set · 정수 · 열거형 키 맵 · 맵 안의 set · 시퀀스 안의 맵 · 세 겹. */
    REFLECT()
    struct ContainerShapeSubject
    {
        REFLECT_BODY();

        PROPERTY()
        set<string> _uniqueTag;

        PROPERTY()
        unordered_set<int32> _uniqueID;

        PROPERTY()
        unordered_map<int32, string> _mapIDToName;

        PROPERTY()
        map<SampleStatus, int32> _mapStatusToCount;

        PROPERTY()
        map<string, set<int32>> _mapGroupToID;

        PROPERTY()
        vector<map<string, int32>> _listScoreTable;

        PROPERTY()
        unordered_map<string, vector<vector<int32>>> _mapNameToGrid;

        PROPERTY()
        int32 _after = 0; ///< 컨테이너 뒤의 칸 — 컨테이너를 읽다 스트림이 어긋나면 여기가 틀린다
    };

    /** @brief 타입 · 프로퍼티 · 함수의 풍부한 메타 샘플입니다(`ReflectionMetadataTest`). */
    REFLECT( Category = "Gameplay", DisplayName = "Meta Test Actor", Tooltip = "Actor for testing rich metadata", HideInMenu, Meta = "CustomTag=SubjectVal, Priority=10" )
    struct MetaTestSubject
    {
        REFLECT_BODY();

        PROPERTY( Category = "Stats", DisplayName = "Health Points", Tooltip = "Current health", NoSave, Inspector = Hidden, Meta = "Units=HP, Clamp=True" )
        int32 _health = 100;

        PROPERTY( Category = "Stats", DisplayName = "Armor", Tooltip = "Armor rating" )
        int32 _armor = 50;

        /** @brief 체력을 100 으로 되돌립니다. */
        FUNCTION( Category = "Actions", DisplayName = "Reset Health", Tooltip = "Resets health to 100", CallInEditor, DevCommand, Meta = "ActionType=Reset", EditorPreview = "HealthReset" )
        void resetHealth() { _health = 100; }
    };

    /**
     * @brief 값이 객체 밖에 있는 프로퍼티(접근자 프로퍼티) 샘플입니다. 씬 컴포넌트의 로컬 TRS 가 트랜스폼 저장소의 칸에 사는 모양의 축소판입니다.
     * @details `_position` 은 필드처럼 붙인 프로퍼티 이름일 뿐이고, 값은 바깥 배열 `s_arrExternalPosition` 의 이 객체 칸(`_storageIndex`)에 있습니다.
     *          `_level` 은 보통 필드입니다. 둘이 한 타입에 섞여도 선언 순서대로 등록되는지, 직렬화가 두 자리를 다 따라가는지 봅니다.
     */
    REFLECT()
    struct ExternalStorageTestSubject
    {
        REFLECT_BODY();

        /** @brief 값 저장소입니다. 객체마다 칸 하나를 씁니다(헤더의 inline 정의는 모듈마다 사본이 생겨 직렬화 테스트 TU 에 정의한다). */
        static float3 s_arrExternalPosition[4];

        /** @brief 이 객체 칸의 위치 값 자리입니다. 리플렉션은 이 함수로 값을 찾습니다. */
        PROPERTY( Name = "_position", Category = "Transform" )
        float3& getPositionRef() const { return s_arrExternalPosition[_storageIndex]; }

        PROPERTY()
        int32 _level{ 0 };

        /** @brief `s_arrExternalPosition` 에서 이 객체가 쓰는 칸입니다. 리플렉션 대상이 아닙니다. */
        uint32 _storageIndex{ 0 };
    };

    /// @brief 별칭으로 적은 컨테이너 — 파서가 벗겨서 컨테이너로 알아봐야 한다(`AliasContainerSubject`).
    using TestAliasScoreList = sw::vector<int32>;
    /// @brief 별칭으로 적은 스칼라 — 이름(int32 의 별칭)이 그대로여야 한다.
    using TestAliasCount = int32;
    /// @brief 컨테이너 원소로 적은 별칭 — 원소 이름도 벗겨 `uint64` 여야 한다(벗기지 않으면 자기 기술형 바이너리가 원소를 읽지 못한다).
    using TestAliasElementID = uint64;

    /** @brief 별칭으로 적은 컨테이너 · 스칼라 · 원소 프로퍼티 샘플입니다(`ReflectionTest.AliasedContainerPropertyIsAContainer`). */
    REFLECT()
    struct AliasContainerSubject
    {
        REFLECT_BODY();

        PROPERTY()
        TestAliasScoreList _listAliasScore;

        PROPERTY()
        TestAliasCount _aliasCount{ 0 };

        PROPERTY()
        sw::vector<TestAliasElementID> _listAliasID;
    };

    /** @brief 고정 배열 프로퍼티 샘플입니다. */
    REFLECT()
    struct FixedArraySubject
    {
        REFLECT_BODY();

        PROPERTY()
        array<int32, 3> _arrSlot{};

        PROPERTY()
        int32 _after{ 0 }; ///< 배열 뒤의 칸 — 배열을 읽다 스트림이 어긋나면 여기가 틀린다
    };

    /** @brief 열거자로 색인하는 배열 프로퍼티 샘플입니다(`ReflectionContainersTest.EnumArrayRoundTripsAsEnumeratorMap`). 텍스트 키는 열거자 이름이다. */
    REFLECT()
    struct EnumArraySubject
    {
        REFLECT_BODY();

        PROPERTY()
        EnumArray<TestTrailingCountEnum, int32> _arrScore{};

        PROPERTY()
        int32 _after{ 0 }; ///< 맵 뒤의 칸 — 칸을 읽다 스트림이 어긋나면 여기가 틀린다
    };

    /** @brief 필수 열거자 표 샘플입니다(`ReflectionContainersTest.RequiredEnumArrayNeedsEveryKey`). 키를 적고 값을 비우면 "없음", 키가 빠지면 RequiredMissing 이다. */
    REFLECT()
    struct RequiredEnumArraySubject
    {
        REFLECT_BODY();

        PROPERTY( Required )
        EnumArray<TestTrailingCountEnum, hashed_string> _arrName{};
    };

    /** @brief optional 칸 샘플입니다(`ReflectionContainersTest.Optional…`). 빈 값 · 0 · 값이 세 형식 모두에서 서로 다르게 왕복해야 한다. */
    REFLECT()
    struct OptionalFieldSubject
    {
        REFLECT_BODY();

        PROPERTY( Min = 0.0, Units = s )
        optional<Duration> _delay{};
        PROPERTY()
        optional<TestTrailingCountEnum> _pick{};
        PROPERTY()
        int32 _after{ 0 }; ///< optional 뒤의 칸 — 칸을 읽다 스트림이 어긋나면 여기가 틀린다
    };

    /** @brief 바깥 문서 읽기 샘플입니다(`ReflectionContainersTest.JSONExternalReadCollectsUnknownKeysAndMovesSecret`). 키 이름은 서비스 계정 키 파일의 꼴이다. */
    REFLECT()
    struct ExternalDocumentSubject
    {
        REFLECT_BODY();

        PROPERTY( Required, Name = "client_email" )
        string _clientEmail{};
        PROPERTY( Required, Name = "private_key" )
        SecretText _privateKey{};
        PROPERTY()
        OptionalFieldSubject _nested{};
    };

    /** @brief 구조체 원소 벡터의 원소 샘플입니다(`ReflectionContainersTest.JSONExternalReadsStructElements`). 스팀 응답의 품목 줄 꼴이라 숫자 · 숫자 글을 둘 다 받는다. */
    REFLECT()
    struct ExternalLineSubject
    {
        REFLECT_BODY();

        PROPERTY( Required, LooseNumber, Name = "itemid" )
        string _itemID{};
        PROPERTY( Required, LooseNumber, Min = 1, Name = "qty" )
        int64 _quantity{ 0 };
    };

    /** @brief 수 칸 하나짜리 샘플입니다(`ReflectionContainersTest.FieldNameWinsOverOtherReaderPredicate`). */
    REFLECT()
    struct SingleCountSubject
    {
        REFLECT_BODY();

        PROPERTY()
        int32 _count{ 0 };
    };

    /** @brief 바깥 문서의 JSON 형식 검사 샘플입니다(`ReflectionContainersTest.JSONExternalScalarShapeMustMatch`). */
    REFLECT()
    struct ExternalScalarSubject
    {
        REFLECT_BODY();

        PROPERTY( Name = "text" )
        string _text{};
        PROPERTY( Name = "count" )
        int64 _count{ 0 };
        PROPERTY( Name = "flag" )
        bool _bFlag{ false };
        PROPERTY( Name = "ratio" )
        float32 _ratio{ 0.0f };
        PROPERTY( Name = "when" )
        optional<int64> _when{};
        PROPERTY( LooseNumber, Name = "looseText" )
        string _looseText{};
        PROPERTY( LooseNumber, Name = "looseCount" )
        int64 _looseCount{ 0 };
    };

    /** @brief 구조체 원소 벡터 칸 샘플입니다(`ReflectionContainersTest.JSONExternalReadsStructElements`). */
    REFLECT()
    struct ExternalListSubject
    {
        REFLECT_BODY();

        PROPERTY( Required, Name = "items" )
        vector<ExternalLineSubject> _listItem{};
    };

    /** @brief 벡터 칸의 숫자 꼴(배열 · 축 객체)과 비밀 컨테이너 거절 샘플입니다(`ReflectionContainersTest.JSONVectorShapesAndSecretContainer`). */
    REFLECT()
    struct VectorShapeSubject
    {
        REFLECT_BODY();

        PROPERTY()
        float3 _offset{};
        PROPERTY( Color )
        float4 _tint{};
        PROPERTY()
        vector<SecretText> _listToken{};
    };

    /** @brief 직접 적은 이름을 앞 밑줄째 그대로 읽는 샘플입니다(`ReflectionContainersTest.JSONExactNameKeepsLeadingUnderscore`). */
    REFLECT()
    struct ExactNameSubject
    {
        REFLECT_BODY();

        PROPERTY( Color, Name = "_Color" )
        float4 _color{};
        PROPERTY( Name = "_minWait" )
        int32 _minimum{ 0 };
        PROPERTY()
        float32 _plain{ 0.0f };
    };

    /** @brief 속성 글 목록의 구조체 원소 샘플입니다(`archer:2`). */
    REFLECT()
    struct TextListEntrySubject
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _id{};
        PROPERTY( Min = 0 )
        int32 _count{ 1 };
    };

    /** @brief 칸이 목록 하나뿐인 구조체 값 샘플입니다(`TagContainer` 꼴). */
    REFLECT()
    struct TextListStructSubject
    {
        REFLECT_BODY();

        PROPERTY()
        vector<hashed_string> _listName{};
    };

    /** @brief 속성 하나에 적는 목록과, 표시 없이 자식 원소가 되는 구조체 목록(`_listUnit`) 샘플입니다(`ReflectionContainersTest.AttributeTextListReadsStructsVectorsAndFixedArrays`). */
    REFLECT()
    struct TextListSubject
    {
        REFLECT_BODY();

        PROPERTY( Name = "units" )
        vector<TextListEntrySubject> _listUnit{};
        PROPERTY( Name = "points" )
        vector<float2> _listPoint{};
        PROPERTY( Name = "slots", Min = 0 )
        int32 _arrSlot[3]{ 1, 1, 1 };
        PROPERTY( Name = "names" )
        TextListStructSubject _names{};
        PROPERTY( Name = "waits", Units = s )
        vector<Duration> _listWait{};
    };

    /** @brief 선언하지 않은 이름을 받는 목록 샘플입니다(`ReflectionContainersTest.ExtraAttributesCollectUndeclaredNames`). */
    REFLECT()
    struct ExtraAttributesSubject
    {
        REFLECT_BODY();

        PROPERTY()
        int32 _limit{ 1 };
        PROPERTY()
        ExtraAttributeList<TextListEntrySubject> _listEntry{};
    };

    /** @brief 칸이 수 목록 하나뿐인 줄 샘플입니다(`<Frame>0.1; 0.2</Frame>`). */
    REFLECT()
    struct ElementTextRowSubject
    {
        REFLECT_BODY();

        PROPERTY( Required )
        vector<float32> _listWeight{};
    };

    /** @brief 범위가 있는 칸 하나뿐인 줄 샘플입니다(`<level>3</level>`). */
    REFLECT()
    struct ElementRangedRowSubject
    {
        REFLECT_BODY();

        PROPERTY( Min = 0, Max = 10 )
        int32 _level{ 1 };
    };

    /** @brief 자식 원소를 가진 줄 샘플입니다(줄 안의 줄). */
    REFLECT()
    struct ElementRowSubject
    {
        REFLECT_BODY();

        PROPERTY( Required )
        hashed_string _name{};
        PROPERTY( Min = 0 )
        int32 _count{ 1 };
        PROPERTY( ChildElement, Name = "tags" )
        vector<hashed_string> _listTag{};
    };

    /** @brief 이름 없는 되풀이 목록 하나만 든 구조체 샘플입니다 — 든 칸의 이름이 줄 이름이다(감싼 원소가 없다). */
    REFLECT()
    struct ElementRowListSubject
    {
        REFLECT_BODY();

        PROPERTY( XMLForm = Repeated )
        vector<ElementRowSubject> _listRow{};
    };

    /** @brief 이름 있는 되풀이 목록 하나만 든 구조체 샘플입니다 — 든 칸은 감싼 원소다. */
    REFLECT()
    struct ElementNamedRowListSubject
    {
        REFLECT_BODY();

        PROPERTY( XMLForm = Repeated, Name = "step" )
        vector<ElementRowSubject> _listStep{};
    };

    /** @brief 자식 원소로 적는 칸 샘플입니다(`ReflectionContainersTest.ChildElementsRoundTrip`). */
    REFLECT()
    struct ElementFieldSubject
    {
        REFLECT_BODY();

        PROPERTY()
        int32 _limit{ 1 };
        PROPERTY()
        ElementRowSubject _source{};
        PROPERTY()
        optional<ElementRowSubject> _target{};
        PROPERTY( ItemElement = "node", Name = "nodes" )
        vector<ElementRowSubject> _listNode{};
        PROPERTY( ItemElement = "Frame", Name = "frames" )
        vector<ElementTextRowSubject> _listFrame{};
        PROPERTY( XMLForm = Repeated, Name = "clip" )
        vector<ElementRowSubject> _listClip{};
        PROPERTY( XMLForm = Repeated, Name = "level" )
        vector<ElementRangedRowSubject> _listLevel{};
        PROPERTY( Name = "in" )
        ElementRowListSubject _inputs{};
        PROPERTY( Name = "plan" )
        ElementNamedRowListSubject _plan{};
    };

    /** @brief 열쇠 칸이 있는 되풀이 원소 샘플입니다(`ReflectionContainersTest.RepeatedRowsRejectTheSameKey`). */
    REFLECT()
    struct KeyedRowSubject
    {
        REFLECT_BODY();

        PROPERTY( InheritKey )
        hashed_string _id{};
    };

    /** @brief 위 원소를 되풀이로 적는 목록 샘플입니다. */
    REFLECT()
    struct KeyedRowsSubject
    {
        REFLECT_BODY();

        PROPERTY( XMLForm = Repeated, Name = "Step" )
        vector<KeyedRowSubject> _listStep{};
    };

    /** @brief 비면 안 되는(`NonEmpty` 는 필수를 함께 켠다) 자식 원소 목록 샘플입니다(`ReflectionContainersTest.NonEmptyElementListMustBeWrittenWithRows`). */
    REFLECT()
    struct ElementNonEmptySubject
    {
        REFLECT_BODY();

        PROPERTY( ChildElement, NonEmpty, Name = "marks" )
        vector<hashed_string> _listMark{};
    };

    /** @brief 종류 키와 열린 이름 목록을 가진 줄 샘플입니다(`ReflectionContainersTest.TypeKeyedRowReadsItsOpenNamesAsAStruct`). 품은 줄 목록(`rows`)도 열린 이름의 글로 온다. */
    REFLECT()
    struct TypeKeyedRowSubject
    {
        REFLECT_BODY();

        PROPERTY( Required )
        string _type{};
        PROPERTY()
        ExtraAttributeList<NamedText> _listArgument{};
    };

    /** @brief 이름과 JSON 원문을 받는 열린 이름 원소 샘플입니다. */
    REFLECT()
    struct RawJSONEntrySubject
    {
        REFLECT_BODY();

        PROPERTY()
        string _key{};
        PROPERTY()
        RawJSONText _rawJSON{};
    };

    /** @brief JSON 원문 칸(`RawJSONText`)과 원문을 받는 열린 이름 목록 샘플입니다(`ReflectionContainersTest.RawJSONKeepsTheWrittenValue`). */
    REFLECT()
    struct RawJSONSubject
    {
        REFLECT_BODY();

        PROPERTY( Name = "body" )
        RawJSONText _body{};
        PROPERTY( Name = "rest" )
        ExtraAttributeList<RawJSONEntrySubject> _listRest{};
    };

    /** @brief 맵 · optional 칸이 담는 구조체 샘플입니다(`StructMapSubject`). */
    REFLECT()
    struct StructMapValueSubject
    {
        REFLECT_BODY();

        PROPERTY( Required )
        int32 _count{ 0 };
        PROPERTY()
        string _label{ "none" };
    };

    /** @brief 구조체를 담은 맵 · optional 칸 샘플입니다(`ReflectionContainersTest.JSONStructMapAndOptionalFollowTheKeyRules`). */
    REFLECT()
    struct StructMapSubject
    {
        REFLECT_BODY();

        PROPERTY( Name = "states" )
        map<SampleStatus, StructMapValueSubject> _mapState{};
        PROPERTY( Name = "names" )
        map<string, StructMapValueSubject> _mapName{};
        PROPERTY()
        optional<StructMapValueSubject> _choice{};
    };

    /** @brief 속성과 본문 칸(`PROPERTY( XMLForm = Text )`)을 함께 가진 원소 샘플입니다(`ReflectionContainersTest.ElementTextReadsAndWritesTheBody`). */
    REFLECT()
    struct ElementTextSubject
    {
        REFLECT_BODY();

        PROPERTY()
        hashed_string _name{};
        PROPERTY( XMLForm = Text )
        vector<int32> _listValue{};
    };

    /** @brief 본문 칸이 필수인 원소 샘플입니다 — 빈 본문은 적지 않은 것이다. */
    REFLECT()
    struct RequiredElementTextSubject
    {
        REFLECT_BODY();

        PROPERTY( Required, XMLForm = Text )
        string _text{};
    };
} // namespace sw
