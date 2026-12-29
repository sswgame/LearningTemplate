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
#include "Core/Registry/RegistrationList.h"

namespace sw
{
    /** @brief 칸을 다 채운 구조체 하나(@p pValuePointer)의 불변식을 세웁니다. */
    using SerializePostReadFunction = void ( * )( void* pValuePointer );

    /** @struct SerializePostReadEntry @brief 등록 줄 하나입니다. 등록한 .cpp 의 정적 저장소에 있습니다. */
    struct SerializePostReadEntry
    {
        static constexpr const utf8* kEntryType = "Serialize post-read handler";

        const utf8*               _pName;     ///< 구조체 형식의 정규 이름(`TypeInfo::_fullyQualifiedName` · `ReflectTypeName::typeFullyQualifiedName<T>()` · Layout 의존 이름과 같은 글)
        SerializePostReadFunction _pPostRead; ///< 읽은 뒤 처리기

        const utf8* getEntryName() const { return _pName; }
        bool        isEntryValid() const { return _pPostRead != nullptr; }
        /** @brief 등록 목록입니다. 등록(모듈 로더 스레드)과 찾기(데이터를 읽는 워커)가 겹쳐 잠금 목록이다. */
        SW_API static LockedRegistrationList<const SerializePostReadEntry>& getEntries();

        /**
         * @brief 정규 이름 @p typeFullyQualifiedName 형식의 처리기가 있으면 칸을 다 채운 @p pObject 에 부릅니다. 반사 직렬화기 · Layout · 상태 바이트의 읽기 끝이 모두 이것을 부른다.
         * @details 객체마다 잠금 목록을 이름으로 한 번 찾는다. 형식 키로 미리 풀어 둘 칸이 없다 — `TypeInfo` 는 Foundation 이고 이 목록은 Engine 이며, Layout 스키마는 이름을 들지 않는다.
         */
        static void apply( string_view typeFullyQualifiedName, void* pObject )
        {
            const SerializePostReadEntry* pEntry = getEntries().findByName( typeFullyQualifiedName );
            if ( pEntry != nullptr )
                pEntry->_pPostRead( pObject );
        }
    };

    /** @brief 형식 정규 이름 → 읽은 뒤 처리기 표입니다. */
    using SerializePostReadRegistry = NamedEntryRegistry<SerializePostReadEntry>;

    /** @brief `SW_SERIALIZE_POST_READ` 가 두는 정적 등록자입니다(모듈이 내려가면 뺀다). */
    SW_DEFINE_NAMED_ENTRY_AUTO_REGISTER( SerializePostReadAutoRegister, SerializePostReadEntry );

    /** @brief @p Function 이 @p T 의 멤버 함수든 `void( void* )` 함수든 `SerializePostReadFunction` 하나로 부릅니다. */
    template <typename T, auto Function>
    struct SerializePostReadThunk
    {
        static void call( void* pValuePointer )
        {
            if constexpr ( std::is_member_function_pointer_v<decltype( Function )> )
                ( static_cast<T*>( pValuePointer )->*Function )();
            else
                Function( pValuePointer );
        }
    };
} // namespace sw

/**
 * @brief 반사 구조체의 읽은 뒤 처리기 @p function(그 형식의 인자 없는 멤버 함수 또는 `SerializePostReadFunction`)을 등록합니다(그 형식의 .cpp, 파일 범위, `namespace sw` 안).
 * @param Type 앞 `::` 없이 이름공간까지 적은 이름(`sw::TagContainer`)입니다. 그 글이 곧 찾는 정규 이름이라, 줄여 적으면 `::Type` 이 풀리지 않아 컴파일되지 않는다.
 * @param id 정적 이름에 붙일 식별자입니다(`TagContainer`).
 */
#define SW_SERIALIZE_POST_READ( Type, id, function )                                                                  \
    static_assert( std::is_class_v<::Type>, "SW_SERIALIZE_POST_READ needs the fully qualified type name (sw::Foo)" ); \
    SW_STATIC_REGISTRATION( serializePostRead, ::sw::SerializePostReadEntry, ::sw::SerializePostReadAutoRegister, id, #Type, &::sw::SerializePostReadThunk<::Type, function>::call )
