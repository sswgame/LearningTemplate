/**
 * @file SerializerSample.h
 * @brief 직렬화 도우미 단위 테스트(`Test/Unit/Engine/Data/Serialization/Serializer`)가 쓰는 반사 타입입니다 — 코드젠을 거쳐 Engine 모듈에 오른다.
 * @details 개발 구성만 코드젠한다(배포 구성은 `Test/` 의 반사 헤더를 훑지 않는다). 컴포넌트가 아닌 값 타입만 둔다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/map.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/TimePoint.h"

#include "Engine/Base/EngineMinimal.h"
#include "Engine/Data/Serialization/Reference/DataPath.h"
#include "Engine/Data/Serialization/Serializer/SecretText.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 비밀 값 샘플입니다 — 글로는 나가지 않고 바이너리로만 왕복한다. */
    REFLECT()
    struct SecretValueSample
    {
        REFLECT_BODY();

        PROPERTY()
        int32 _visible{ 0 };

        PROPERTY()
        Secret32 _digest{};

        PROPERTY()
        SecretText _password{};

        PROPERTY()
        SecretBytes _ticket{};
    };

    /** @brief 비밀을 구조체 칸 · 구조체 원소로 품은 샘플입니다 — 안쪽 칸 하나를 못 읽어 칸째 orphan 이 될 때 원문의 비밀이 남지 않는지 본다. */
    REFLECT()
    struct SecretHolderSample
    {
        REFLECT_BODY();

        PROPERTY()
        SecretValueSample _inner{};

        PROPERTY()
        vector<SecretValueSample> _listInner{};
    };

    /** @brief 이름 · 강제 변환 샘플의 열거형입니다. */
    ENUM()
    enum class SerializerSampleMode : uint8
    {
        Off,
        Slow,
        Fast,
    };

    /**
     * @brief 직렬화 도우미 샘플 — 범위 있는 정수, 실수, 글, 좁은 정수, 열거형, 이웃한 비트필드 둘, 기본값 있는 칸, 데이터 경로(`DataPath`)입니다.
     * @details 비트필드 둘은 같은 바이트에 산다 — 한 칸을 쓰는 도우미가 이웃 비트를 지우는지 본다.
     */
    REFLECT()
    struct SerializerSample
    {
        REFLECT_BODY();

        PROPERTY( Min = 0, Max = 100 )
        int32 _count = 0;

        PROPERTY()
        float32 _ratio = 0.0f;

        PROPERTY()
        string _name;

        PROPERTY()
        uint8 _small = 0;

        PROPERTY()
        SerializerSampleMode _mode = SerializerSampleMode::Off;

        PROPERTY()
        uint8 _bFirst : 1;

        PROPERTY()
        uint8 _bSecond : 1;

        PROPERTY()
        optional<int32> _limit{};

        PROPERTY()
        DataPath _path;

        SerializerSample()
            : _bFirst{ 0 }
            , _bSecond{ 0 }
        {
        }
    };

    /** @brief 다른 샘플에 품는 구조체 샘플입니다 — `_count` · `_name` 만 `SerializerSample` 과 이름이 같다. */
    REFLECT()
    struct SerializerSamplePart
    {
        REFLECT_BODY();

        PROPERTY()
        int32 _count = 0;

        PROPERTY()
        string _name;

        PROPERTY()
        float32 _extra = 1.5f;
    };

    /** @brief 원소로 적히는 칸(글 목록 · 중첩 구조체)과 속성으로 적히는 칸이 함께 있는 샘플입니다. */
    REFLECT()
    struct SerializerSampleGroup
    {
        REFLECT_BODY();

        PROPERTY()
        vector<string> _listText;

        PROPERTY()
        SerializerSamplePart _part;

        PROPERTY()
        int32 _count = 0;
    };

    /** @brief 시각 칸 샘플입니다. 옛 int64 칸(`SerializerSampleTickCount`)과 칸 이름이 같아 글 · 값 바이트가 같은지 견준다. */
    REFLECT()
    struct SerializerSampleTime
    {
        REFLECT_BODY();

        PROPERTY( Name = "timeMs" )
        UnixMilliseconds _time{};

        PROPERTY()
        MonotonicNanoseconds _monotonic{};
    };

    /** @brief `SerializerSampleTime` 이 옮겨 오기 전의 모양입니다(시각을 int64 칸으로 든다). */
    REFLECT()
    struct SerializerSampleTickCount
    {
        REFLECT_BODY();

        PROPERTY( Name = "timeMs" )
        int64 _timeMs = 0;

        PROPERTY()
        int64 _monotonic = 0;
    };

    /** @brief 범위가 있는 시각 · 벡터 칸 샘플입니다(`ValueSerializerTest.RangeChecksTimePointTicksAndVectorComponents`). 시각 경계는 틱 수, 벡터 경계는 성분마다다. */
    REFLECT()
    struct SerializerSampleRanged
    {
        REFLECT_BODY();

        PROPERTY( Min = 1000, Max = 2000 )
        UnixMilliseconds _openAt{ 1500 };

        PROPERTY( Min = 10 )
        MonotonicMilliseconds _deadline{ 10 };

        PROPERTY( Min = -1, Max = 1 )
        float3 _offset{};

        PROPERTY( Min = 0 )
        vector<UnixMilliseconds> _listOpenAt;
    };

    /** @brief 길이 상한(`MaxCount`)이 있는 글 · 목록 칸 샘플입니다(`ValueSerializerTest.MaxCountRejectsLongerValuesOnRead`). */
    REFLECT()
    struct SerializerSampleCounted
    {
        REFLECT_BODY();

        PROPERTY( MaxCount = 4 )
        string _name;

        PROPERTY( MaxCount = 2 )
        vector<int32> _listValue;

        PROPERTY()
        vector<int32> _listFree;
    };

    /** @brief 기본값이 0 이 아닌 칸 샘플입니다(`XMLSerializerPropertyTest.FileTextOmitsDefaultValues`). 구조체 칸은 그 형식의 기본값과 다른 값에서 시작한다. */
    REFLECT()
    struct SerializerSampleDefaults
    {
        REFLECT_BODY();

        PROPERTY( InheritKey )
        string _key;

        PROPERTY( Required )
        int32 _needed = 3;

        PROPERTY()
        int32 _plain = 7;

        PROPERTY()
        optional<int32> _limit{ 4 };

        PROPERTY()
        SerializerSamplePart _part;

        PROPERTY()
        vector<SerializerSamplePart> _listPart;

        SerializerSampleDefaults() { _part._count = 9; }
    };

    /** @brief 겹친 열쇠 샘플의 원소입니다. */
    REFLECT()
    struct SerializerSampleKeyedRow
    {
        REFLECT_BODY();

        PROPERTY( InheritKey )
        hashed_string _id{};
    };

    /** @brief 열쇠 있는 목록과 맵 샘플입니다(`XMLSerializerPropertyTest.RepeatedKeysFailTheStrictRead`). */
    REFLECT()
    struct SerializerSampleKeyed
    {
        REFLECT_BODY();

        PROPERTY()
        vector<SerializerSampleKeyedRow> _listRow;

        PROPERTY()
        map<string, int32> _mapCount;
    };
} // namespace sw
