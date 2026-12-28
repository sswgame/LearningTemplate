/**
 * @file SerializePurpose.h
 * @brief 직렬화가 무엇을 위해 쓰고 읽는지(저작 · 스냅샷 · 세이브)와 어떤 형식으로 쓰는지(XML · JSON · 바이너리)를 나타내는 열거형입니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    /**
     * @enum SerializePurpose
     * @brief 직렬화가 무엇을 위해 쓰고 읽는지입니다. 필드 플래그와 함께 어떤 필드를 쓰는지 정합니다.
     * @details 판정 표는 `PropertySerializer::shouldSerializeProperty` 한 곳이다.
     *          | 필드 | Authoring | Snapshot | SaveGame |
     *          | 없음 | 씀 | 씀 | 타입에 `SaveGame` 필드가 없으면 씀 |
     *          | `Transient` | 안 씀 | 안 씀 | 안 씀 |
     *          | `RuntimeState` | 안 씀(파일에 있으면 로드 오류) | 씀 | 타입에 `SaveGame` 필드가 없으면 씀 |
     *          | `SaveGame` | 씀(`RuntimeState` 와 함께면 안 씀) | 씀 | 씀 |
     */
    ENUM()
    enum class SerializePurpose : uint8
    {
        Authoring, ///< 저작 파일입니다(씬 · 프리팹 · 데이터 파일, 쿠킹, 에디터의 복사 · 복제 · 되돌리기)
        Snapshot,  ///< 같은 실행 안에서 상태를 옮깁니다(플레이 세션 복원, 핫 리로드, 씬 넘김, 게임 상태 봉투)
        SaveGame,  ///< 세이브 파일입니다. `SaveGame` 필드가 하나라도 있는 타입(옵트인)은 그것만 쓰고 읽습니다
        Count,
    };

    /**
     * @enum SerializeFormat
     * @brief 리플렉션 직렬화의 형식입니다. 오브젝트 상태 · 프리팹 · 아카이브 · 형식 옮기기의 입구가 형식마다 이름을 두지 않고 이 값을 인자로 받습니다.
     * @details 언리얼 `FArchive` 는 형식을 아카이브 종류로, `FJsonSerializer` 는 따로 둔 클래스로 가른다. 여기는 형식이 셋뿐이고 처리 순서가 같아 열거 인자 하나로 고른다.
     *          글을 돌려주는 입구(XML · JSON)에 `Binary` 를 주면 오류이고, 바이너리는 바이트 버퍼를 받는 오버로드로 간다.
     */
    ENUM()
    enum class SerializeFormat : uint8
    {
        XML,    ///< 저작 원본의 기본 형식입니다
        JSON,   ///< 도구 사이에서 주고받는 글입니다
        Binary, ///< 쿠킹본 · 스냅샷 · 세이브의 바이트입니다
    };
} // namespace sw
