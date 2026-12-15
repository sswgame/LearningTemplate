/**
 * @file NamedEntryRegistry.h
 * @brief 이름 → 정적 등록 줄 표의 공통 함수 `NamedEntryRegistry<TEntry>` 입니다(동작 · 조건 · 지역 모듈 종류 · 화면 스위치 · 감시 값 · 에디터 확장 종류 등).
 * @details 저장소(정적 목록)는 항목 형식의 이미지가 하나 정의하고(`TEntry::getEntries`), 올리기 · 내리기 · 찾기 · 훑기 · 이름 목록 · 세대는 여기 한 벌이다. 표마다 손으로 쓰던
 *          등록 함수 묶음과 손 등록자(등록 자리를 남기지 않아 겹친 이름이 시작 검사를 지나갔다)를 대신한다.
 *          정본: 등록 줄은 모두 `RegistrationList`(겹침 · 순서 · 세대)에 오르고 형식 있는 읽기는 이 틀 하나로 한다(언리얼 `IModularFeatures` · Godot `ClassDB` 처럼 표 하나, 등록 시점은 등록자가 고른다).
 *          항목 형식이 갖출 것 셋: `static RegistrationList<const TEntry>& getEntries()` 또는 `static LockedRegistrationList<const TEntry>& getEntries()`(내보낸 함수,
 *          겹친 이름에 멈출 표는 `RegistrationList<const TEntry, DuplicateNamePolicy::Fatal>` — `OnlineProtocolEntry`. 목록 항목은 `TEntry` 의 기반이어도 된다 — 에디터 확장 종류는
 *          내보낸 함수를 한 벌로 두려고 `RegistrationList<const EditorExtensionRegistration>` 을 든다),
 *          `kEntryKind`(거절 로그의 영문 이름), `getEntryName()`(`const utf8*` 또는 글).
 *          고를 것 둘: `int32 getEntryOrder() const`(`ByOrderThenName` 목록의 정렬 값), `bool isEntryValid() const`(필수 함수 칸이 찼는지 — 거짓이면 거절 로그를 남긴다).
 *          잠금 없는 목록(`RegistrationList`)은 게임 스레드와 정적 초기화에서만 만지는 표가 쓴다. 등록(모듈 로더 스레드)과 찾기(데이터를 읽는 스레드)가 겹치면 `LockedRegistrationList` 다.
 *          표에만 있는 일(모두 부르기 · 그리기)은 이 형식을 물려받은 레지스트리가 더한다(`UIScreenSwitches` · `CanvasOverlays`).
 *          이 헤더는 목록 본문(`RegistrationList.h`)을 읽지 않는다 — 함수 몸통은 부르는 TU 에서만 만들어지므로, 등록 · 찾기 TU 와 `getEntries()` 를 인라인으로 부르는
 *          헤더가 `RegistrationList.h` 를 include 한다(등록자 형식만 정의하는 항목 헤더는 읽지 않는다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Registry/StaticRegistrar.h"

#include <type_traits>

namespace sw
{
    /** @brief `NamedEntryRegistry` 가 항목의 고를 멤버(`getEntryOrder` · `isEntryValid`)를 찾는 형식 특성입니다. */
    template <typename TEntry, typename = void>
    struct HasEntryOrder : std::false_type
    {
    };
    template <typename TEntry>
    struct HasEntryOrder<TEntry, std::void_t<decltype( std::declval<const TEntry&>().getEntryOrder() )>> : std::true_type
    {
    };
    template <typename TEntry, typename = void>
    struct HasEntryValidity : std::false_type
    {
    };
    template <typename TEntry>
    struct HasEntryValidity<TEntry, std::void_t<decltype( std::declval<const TEntry&>().isEntryValid() )>> : std::true_type
    {
    };

    /** @struct NamedEntryRegistry @brief 파일 머리말 참고. */
    template <typename TEntry>
    struct NamedEntryRegistry
    {
        /** @brief 올립니다. 같은 줄이 이미 올라 있어도 true 입니다. null · 빈 이름 · 빈 필수 칸(`isEntryValid`) · 겹친 이름이면 공용 오류 로그를 남기고 false 입니다(먼저 것을 둔다). */
        [[nodiscard]] static bool registerEntry( const TEntry* pEntry )
        {
            if ( isEntryAccepted( pEntry ) == false )
                return false;
            const auto& entryName = pEntry->getEntryName(); // 값으로 짓는 이름(`FormatUpgradeStep`)도 이 함수 끝까지 산다
            // 이미 올라 있으면 성공이다. 거짓을 주면 등록자가 내리지 않아 사라진 줄이 목록에 남는다.
            const RegistrationResult result = TEntry::getEntries().addLogged( pEntry, TEntry::kEntryKind, internal::toRegistrationName( entryName ), getOrder( *pEntry ) );
            return result == RegistrationResult::Added || result == RegistrationResult::AlreadyPresent;
        }
        static void unregisterEntry( const TEntry* pEntry )
        {
            (void)TEntry::getEntries().remove( pEntry ); // 올라 있지 않은 줄을 빼는 것은 할 일이 없다
        }
        /**
         * @brief `registerEntry` 와 같이 보고 올린 뒤 그 등록을 소유하는 구독을 돌려줍니다. 구독이 풀리면 뺀다. 정적 등록자와 실행 중에 지은 줄이 같은 길로 올린다.
         * @details 거절이면 빈 구독입니다. 이미 올라 있어도(`AlreadyPresent`) 빈 구독이다 — 먼저 받은 구독이 그 등록을 쥔다(`registerEntry` 는 이때 true 다).
         */
        [[nodiscard]] static Subscription subscribeEntry( const TEntry* pEntry )
        {
            if ( isEntryAccepted( pEntry ) == false )
                return {};
            const auto& entryName = pEntry->getEntryName(); // `registerEntry` 와 같은 까닭으로 끝까지 든다
            return TEntry::getEntries().addSubscribed( pEntry, TEntry::kEntryKind, internal::toRegistrationName( entryName ), getOrder( *pEntry ) );
        }

        /** @brief 이름의 등록 줄입니다. 없으면 nullptr 입니다(대소문자 규칙은 목록이 정한다). */
        static const TEntry* find( string_view name ) { return static_cast<const TEntry*>( TEntry::getEntries().findByName( name ) ); }
        /** @brief 이 종류의 목록입니다. */
        static decltype( auto ) getList() { return TEntry::getEntries(); }
        /** @brief 올라 있는 줄 수입니다(잠금 없는 목록만). */
        static uint32 getCount() { return TEntry::getEntries().getCount(); }
        /** @brief 순서대로 index 번째 줄입니다(잠금 없는 목록만). */
        static const TEntry& getAt( uint32 index ) { return static_cast<const TEntry&>( *TEntry::getEntries().getAt( index ) ); }
        /** @brief @p pEntry 가 지금 등록되어 있는지입니다(훑기 — 세대가 바뀐 뒤에만 부른다). */
        static bool isRegistered( const TEntry* pEntry ) { return TEntry::getEntries().contains( pEntry ); }
        /**
         * @brief 등록 줄이 빠질 때마다 오르는 세대입니다(모듈을 내리거나 바꿔 올릴 때). 컴파일한 호출은 읽을 때의 값을 들고, 다르면 부르기 전에 줄이 아직 있는지 본다.
         * @details 배포 빌드는 등록을 빼지 않아 늘 0 이다. 부르기는 원자 읽기 하나로 끝난다.
         */
        static uint32 getRemovalGeneration() { return TEntry::getEntries().getRemovalGeneration(); }
        /** @brief 등록된 이름을 등록 순서대로 뒤에 붙입니다(편집기의 고르기 목록). */
        static void collectNames( vector<string>& outListName ) { TEntry::getEntries().collectNames( outListName ); }
        /** @brief 등록된 모든 이름을 ", " 로 이은 글입니다(모르는 이름 오류에 보인다). */
        static string joinNames() { return TEntry::getEntries().joinNames(); }

    private:
        /** @brief null · 빈 이름 · 빈 필수 칸(`isEntryValid`)이면 공용 오류 로그를 남기고 false 입니다. */
        [[nodiscard]] static bool isEntryAccepted( const TEntry* pEntry )
        {
            const auto getName = []( const TEntry& entry ) -> decltype( auto )
            { return entry.getEntryName(); };
            const auto isComplete = []( const TEntry& entry )
            {
                if constexpr ( HasEntryValidity<TEntry>::value )
                    return entry.isEntryValid();
                else
                    return true;
            };
            return validateRegistration( pEntry, TEntry::kEntryKind, getName, isComplete );
        }
        static int32 getOrder( const TEntry& entry )
        {
            if constexpr ( HasEntryOrder<TEntry>::value )
                return entry.getEntryOrder();
            else
                return 0;
        }
    };
} // namespace sw

/**
 * @brief `NamedEntryRegistry<EntryType>` 에 올리는 정적 등록자 형식 @p RegistrarType 을 정의합니다(헤더, `namespace sw` 안).
 * @details 생성자가 템플릿이라(기본 인자 `TRegistry`) 올리기 · 내리기 함수의 주소는 등록자를 만드는 TU 에서만 잡힌다. 일반 생성자면 헤더를 읽는 TU 마다
 *          함수 몸통이 만들어져 모두 목록 본문(`RegistrationList.h`)을 읽어야 했다.
 */
#define SW_DEFINE_NAMED_ENTRY_REGISTRAR( RegistrarType, EntryType )                                                           \
    struct RegistrarType final : ::sw::StaticRegistrar<const EntryType*>                                                      \
    {                                                                                                                         \
        template <typename TRegistry = ::sw::NamedEntryRegistry<EntryType>>                                                   \
        explicit RegistrarType( const EntryType* pEntry, ::sw::SourceLocation site = ::sw::SourceLocation::current() )        \
            : ::sw::StaticRegistrar<const EntryType*>{ pEntry, &TRegistry::registerEntry, &TRegistry::unregisterEntry, site } \
        {                                                                                                                     \
        }                                                                                                                     \
    }
