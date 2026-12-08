/**
 * @file SerializePostReadEntry.h
 * @brief 칸 사이 불변식이 있는 구조체(태그 목록의 정렬 · 유일)가 읽은 뒤 처리기를 올리는 등록 줄입니다. 세 형식의 객체 읽기 끝(`ObjectReadSession::finish`)이 형식 이름으로 찾아 부른다.
 * @details 직렬화기는 칸 하나하나를 반사로 채우고 칸 사이의 규칙을 모른다. 그 형식을 칸으로 가진 쪽마다 읽은 뒤에 고치게 두면 빠진 곳이 조용히 틀린다.
 *          형식은 위 층(Object)에 있고 직렬화기는 아래 층이라, 형식이 자기 .cpp 에서 `SW_SERIALIZE_POST_READ` 한 줄로 올린다.
 *          언리얼 `PostSerialize` · 유니티 `ISerializationCallbackReceiver.OnAfterDeserialize` 자리다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Registry/NamedEntryRegistry.h"

namespace sw
{
    /** @brief 칸을 다 채운 구조체 하나(@p pValuePointer)의 불변식을 세웁니다. */
    using SerializePostReadFunction = void ( * )( void* pValuePointer );

    /** @struct SerializePostReadEntry @brief 등록 줄 하나입니다. 등록한 .cpp 의 정적 저장소에 있습니다. */
    struct SerializePostReadEntry
    {
        static constexpr const utf8* kEntryKind = "Serialize post-read handler";

        const utf8*               _pName;     ///< 구조체 형식 이름(`TypeInfo::_name`)
        SerializePostReadFunction _pPostRead; ///< 읽은 뒤 처리기

        const utf8* getEntryName() const { return _pName; }
        bool        isEntryValid() const { return _pPostRead != nullptr; }
        /** @brief 등록 목록입니다. 등록(모듈 로더 스레드)과 찾기(데이터를 읽는 워커)가 겹쳐 잠금 목록이다. */
        SW_API static LockedRegistrationList<const SerializePostReadEntry>& getEntries();
    };

    /** @brief 형식 이름 → 읽은 뒤 처리기 표입니다. */
    using SerializePostReadRegistry = NamedEntryRegistry<SerializePostReadEntry>;

    /** @brief `SW_SERIALIZE_POST_READ` 가 두는 정적 등록자입니다(모듈이 내려가면 뺀다). */
    SW_DEFINE_NAMED_ENTRY_REGISTRAR( SerializePostReadRegistrar, SerializePostReadEntry );
} // namespace sw

/** @brief 반사 구조체 @p Type 의 읽은 뒤 처리기 @p function(`SerializePostReadFunction`)을 등록합니다(그 형식의 .cpp, 파일 범위, `namespace sw` 안). */
#define SW_SERIALIZE_POST_READ( Type, function ) \
    SW_STATIC_REGISTRATION( serializePostRead, ::sw::SerializePostReadEntry, ::sw::SerializePostReadRegistrar, Type, #Type, function )
