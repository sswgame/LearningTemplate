/**
 * @file RegistrationList.h
 * @brief 레지스트리의 공통 목록 `RegistrationList`(중복 거절 · 정렬 · 이름 찾기 · 훑기 · 이름 사본 · 리로드 대체)와 정적 등록자입니다.
 *        값을 보관하는 표도 같은 목록에 항목 소유를 넘긴다(`addOwnedLogged`, 덮기와 그림자 복원은 `addOverride`).
 */
#pragma once
#include "Core/Algorithm/ContainerUtil.h"
#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/BuildConfig.h"
#include "Core/Base/Macros.h"
#include "Core/Base/SourceLocation.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/IDAllocator.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Delegate/SubscriptionList.h"
#include "Core/Hash/Hash.h"
#include "Core/Memory/Memory.h"
#include "Core/Registry/ModuleObjectRegistrar.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/StringUtil.h"

namespace sw
{
    /**
     * @struct RegistrationReloadScope
     * @brief 핫 리로드가 교체 이미지를 올리는 동안 켜 두는 플래그입니다(`ModuleHotReloadManager` 가 새 이미지를 올리는 동안 잡는다). 켜진 동안 `RegistrationList::add` 는
     *        같은 이름의 등록을 거절하지 않고 대체합니다.
     * @details 새 이미지의 정적 등록자는 옛 이미지가 아직 도는 동안 돈다. 옛 등록이 이름을 쥐고 있어 새 등록이 거절되면, 옛 이미지가 내려간 뒤 그 이름이 아무것도 가리키지 않는다
     *          (리로드한 개발 명령 · 감시 값 · 시나리오 단계가 사라진다). 대체된 옛 등록은 목록이 그림자로 보관한다 — 옛 이미지가 내려가며 빼면 버리고, 새 이미지가 취소되면 복원한다.
     *          플래그는 프로세스에 하나이고 게임 스레드에서만 쓴다(정적 초기화가 로드하는 스레드에서 돈다). 중첩할 수 있다.
     */
    struct SW_API RegistrationReloadScope
    {
#if SW_WITH_DYNAMIC_MODULES
        RegistrationReloadScope();
        ~RegistrationReloadScope();
        RegistrationReloadScope( const RegistrationReloadScope& )            = delete;
        RegistrationReloadScope& operator=( const RegistrationReloadScope& ) = delete;

        /** @brief 교체 이미지를 올리는 중이면 true 입니다. */
        static bool isActive();
#else
        /** @brief 배포 빌드는 모듈을 바꿔 올리지 않는다 — 늘 false 라 목록의 대체 · 그림자 분기가 컴파일에서 빠진다. */
        static constexpr bool isActive() { return false; }
#endif
    };
} // namespace sw

namespace sw
{
    /**
     * @class RegistrationListBase
     * @brief 살아 있는 `RegistrationList` 를 한곳에서 열거하는 연결 고리입니다(진단 · 테스트용 — 소유 관리자가 아닙니다).
     * @details 목록은 만들어질 때 자기 이름(`getListName`)과 함께 전역 연결 목록에 오르고, 사라질 때 빠집니다. 노드는 목록 자신이라 할당이 없고
     *          연결 목록의 머리와 잠금이 상수 초기화라, 다른 번역 단위의 정적 초기화 · 모듈 언로드 중에도 안전합니다.
     *          열거(`collect`)는 잠금 안에서 포인터만 모읍니다. 항목 수와 이름은 각 목록의 소유자 잠금 밖에서 읽으므로, 등록이 멈춘 때(테스트 · 진단)에만 읽습니다.
     */
    class SW_API RegistrationListBase
    {
    public:
        RegistrationListBase( const RegistrationListBase& )            = delete;
        RegistrationListBase& operator=( const RegistrationListBase& ) = delete;

        /** @brief 목록의 이름입니다(만든 곳이 정한 영문 식별자 — 정적 테이블은 소유 레지스트리 이름, 인스턴스 테이블은 멤버 역할). */
        const utf8* getListName() const { return _pListName; }

        /** @brief 올라 있는 항목 수입니다. */
        virtual uint32 getCount() const = 0;
        /** @brief 순서대로 index 번째 항목을 올릴 때 복사한 이름입니다(이름 없는 등록은 빈 글). */
        virtual const string& getNameAt( uint32 index ) const = 0;

        /** @brief 지금 살아 있는 목록을 @p outListRegistration 에 담습니다(비운 뒤 채웁니다). 나중에 만든 것이 먼저입니다. */
        static void collect( vector<const RegistrationListBase*>& outListRegistration );
        /** @brief 지금 살아 있는 목록 수입니다. */
        static uint32 getListCount();

        /**
         * @brief 이 뒤로 목록이 저장소를 키울 때 처음 저장소를 보관할지 정합니다(`RegistrationList::keepStorageBeforeGrowth`). 앞의 값을 돌려줍니다.
         * @details 종료 누수 창을 여는 곳(`MemoryProfiler::captureMemoryLeakBaseline`)이 켭니다. 기준선 전의 키우기(정적 초기화 · 엔진 기동)는 보관하지 않는다 —
         *          보관하는 블록이 기준선 때의 블록이어야, 기준선 뒤에 오른 항목이 다 빠졌을 때 돌아갈 곳이 된다. 끄는 것은 테스트가 원래 값으로 되돌릴 때뿐이다.
         */
        static bool setStorageKeptOnGrowth( bool bKeep );
        /** @brief 목록이 저장소를 키울 때 기준선 때 저장소를 보관하는지입니다. */
        static bool isStorageKeptOnGrowth();

    protected:
        /** @brief 전역 연결 목록에 오릅니다. */
        explicit RegistrationListBase( const utf8* pListName );
        ~RegistrationListBase();

        /** @brief 연결 목록에서 빠집니다. 파생이 소멸자 첫머리에서 부릅니다(파생 부분이 부서진 뒤에 열거가 가상 함수를 부르지 않게). 두 번 불러도 됩니다. */
        void unlink();

    private:
        const utf8*           _pListName;
        RegistrationListBase* _pPrevious;
        RegistrationListBase* _pNext;
        uint8                 _bLinked : 1;
    };
} // namespace sw

namespace sw
{
    /** @brief 목록이 항목을 늘어놓는 순서입니다. */
    enum class RegistrationOrder : uint8
    {
        Insertion,       ///< 등록한 순서(빼도 남은 것의 순서는 그대로)
        ByOrderThenName, ///< (순서 값, 이름) 사전순 — 정적 초기화 순서가 번역 단위마다 다른 등록자(에디터 확장)를 위해
    };

    /** @brief `RegistrationList::add` 의 결과입니다. */
    enum class RegistrationResult : uint8
    {
        Added,          ///< 새로 올렸습니다
        AlreadyPresent, ///< 같은 객체가 이미 올라 있습니다(멱등 — 할 일이 없습니다)
        NullItem,       ///< nullptr 은 올리지 않습니다
        EmptyName,      ///< 이름을 요구하는 목록(`bRequireName`)에 이름이 비었습니다
        DuplicateName,  ///< 같은 이름의 다른 객체가 이미 올라 있습니다 — 먼저 것을 둡니다
    };

    /**
     * @brief 같은 이름(또는 번호)의 다른 등록이 이미 있을 때 레지스트리가 하는 일입니다. 레지스트리는 겹침 문구와 심각도를 따로 정하지 않고 이 값만 고릅니다.
     * @details 두 정책 모두 `Registration.DuplicateName` 오류 줄 하나(두 자리 포함)를 남깁니다. 정적 등록자가 올리는 중의 겹침은 정적 등록 거절로 세어 시작 단계가 로드 오류로 멈춥니다.
     *          기본이 `Reject` 인 까닭: 부른 쪽이 거절을 돌려받아 되돌리거나(서비스 범위 · 요청 번호) 테스트가 겹침을 되묻는다. 언리얼 · Godot 의 클래스 · 콘솔 변수 등록도 오류를 남기고 먼저 것을 둔다.
     */
    enum class DuplicateNamePolicy : uint8
    {
        Reject, ///< 먼저 것을 두고 거절을 돌려준다(`DuplicateName` · false)
        Fatal,  ///< 오류 줄을 남기고 프로세스를 멈춘다. 겹치면 다른 프로세스와의 약속(알림 중계 · 메시지 종류)이 조용히 깨지는 표가 고른다
    };

    /**
     * @brief 거절된 등록(`DuplicateName` · `EmptyName` · `NullItem`)을 오류 로그로 남깁니다. `Added` · `AlreadyPresent` 는 아무것도 하지 않습니다.
     * @param pWhat 등록 대상의 영문 이름입니다("Debug HUD section"). 문자열 리터럴이어야 합니다.
     * @param name 거절된 항목의 이름입니다.
     * @details 로그 id 는 `Registration.DuplicateName` · `Registration.EmptyName` · `Registration.NullItem` 입니다. 레지스트리가 손으로 문구를 쓰지 않도록 `addLogged` 가 부릅니다.
     */
    SW_API void reportRegistrationRejected( RegistrationResult result, const utf8* pWhat, string_view name );
    /**
     * @brief 위와 같고, 겹친 이름이면 먼저 오른 항목 @p pExistingItem 의 정적 등록 자리와 지금 등록하는 정적 등록자의 자리를 함께 찍습니다.
     * @details 정적 등록자(`StaticRegistrar`)가 올리는 중에 거절되면 정적 등록 거절로 센다(`collectRejectedStaticRegistrations`) — 시작 단계(`App --test` · `-scenario`)가 0 이 아니면
     *          로드 오류로 멈춘다. 예전에는 오류 줄 하나만 남고 뒤의 등록이 조용히 빠져, 두 갈래가 같은 감시 값 · 단계를 더한 것이 전체 검증 중간에야 드러났다.
     */
    SW_API void reportRegistrationRejected( RegistrationResult result, const utf8* pWhat, string_view name, const void* pExistingItem );
    /** @brief 위와 같고, 겹친 이름이면 @p policy 를 따릅니다(`Fatal` 이면 오류 줄 뒤에 멈춘다). 손으로 짠 표(번호 키 · 소유 값)도 겹침은 이것으로 알린다. */
    SW_API void reportRegistrationRejected( RegistrationResult result, const utf8* pWhat, string_view name, const void* pExistingItem, DuplicateNamePolicy policy );
    /** @brief 자리를 스스로 아는 정적 등록(테스트 케이스 `SW_TEST_CASE`)이 겹친 이름을 알립니다 — 두 자리를 찍고 정적 등록 거절로 센다. */
    SW_API void reportDuplicateRegistration( const utf8* pWhat, string_view name, SourceLocation existing, SourceLocation rejected );
    /** @brief 개발 구성에서 반드시 걸려야 하는 칸(@p pSlotName)이 비었다고 적고 멈춥니다(`RegistrationSlot::getDevRequired`). */
    [[noreturn]] SW_API void reportDevRegistrationMissing( const utf8* pSlotName );
    /**
     * @brief 지금까지 겹친 이름으로 거절된 정적 등록의 줄입니다(두 자리 포함, 앞의 몇 줄만 — 나머지는 수만 `(+N more)` 줄로). 비면 겹친 정적 등록이 없다.
     * @details 시작 단계가 부른다 — 비지 않으면 로드 오류로 시작하지 않는다(`TestRunner::run` · `AutomationSessionSubsystem::begin`).
     */
    [[nodiscard]] SW_API vector<string> collectRejectedStaticRegistrations();

    namespace internal
    {
        /** @brief 등록 줄이 내는 이름(`const utf8*` · `string_view` · `string`)을 거절 판정 · 로그에 쓰는 글로 바꿉니다. null 글은 빈 이름입니다. */
        inline string_view toRegistrationName( const utf8* pName )
        {
            return pName != nullptr ? string_view{ pName } : string_view{};
        }
        inline string_view toRegistrationName( string_view name )
        {
            return name;
        }
        inline string_view toRegistrationName( const string& name )
        {
            return string_view{ name };
        }
    } // namespace internal

    /**
     * @brief 목록에 올리기 전에 등록 줄 하나를 봅니다. null 이면 `NullItem`, 이름이 비면 `EmptyName`, 필수 칸이 비면 `NullItem` 으로 거절하고 사유마다 공용 로그를 남깁니다.
     * @param getName 줄의 이름을 내는 함수입니다(`const utf8*` · `string_view` · `string`).
     * @param isComplete 줄의 필수 칸(본문 함수 등)이 다 찼으면 true 를 내는 함수입니다.
     * @details 레지스트리마다 사유를 손으로 고르면 순서와 사유가 갈라지고, 로그 없이 false 만 내면 등록자가 그 줄 없이 조용히 기동한다.
     */
    template <typename T, typename TGetName, typename TIsComplete>
    [[nodiscard]] bool validateRegistration( const T* pItem, const utf8* pWhat, TGetName&& getName, TIsComplete&& isComplete )
    {
        if ( pItem == nullptr )
        {
            reportRegistrationRejected( RegistrationResult::NullItem, pWhat, string_view{} );
            return false;
        }
        const auto&       itemName = getName( *pItem ); // 값으로 짓는 이름도 이 함수 끝까지 산다
        const string_view name     = internal::toRegistrationName( itemName );
        if ( name.empty() )
        {
            reportRegistrationRejected( RegistrationResult::EmptyName, pWhat, name );
            return false;
        }
        if ( isComplete( *pItem ) == false )
        {
            reportRegistrationRejected( RegistrationResult::NullItem, pWhat, name );
            return false;
        }
        return true;
    }

    /** @brief 필수 칸이 없는 표의 `validateRegistration` 입니다(null · 빈 이름만 거절). */
    template <typename T, typename TGetName>
    [[nodiscard]] bool validateRegistration( const T* pItem, const utf8* pWhat, TGetName&& getName )
    {
        return validateRegistration( pItem, pWhat, std::forward<TGetName>( getName ), []( const T& )
        { return true; } );
    }

    /** @brief 이름으로 찾지 않는 표의 `validateRegistration` 입니다. null 이거나 필수 칸이 빈 줄을 `NullItem` 으로 거절합니다. */
    template <typename T, typename TIsComplete>
    [[nodiscard]] bool validateUnnamedRegistration( const T* pItem, const utf8* pWhat, TIsComplete&& isComplete )
    {
        if ( pItem != nullptr && isComplete( *pItem ) )
            return true;
        reportRegistrationRejected( RegistrationResult::NullItem, pWhat, string_view{} );
        return false;
    }

    /** @brief 필수 칸이 없는 표의 `validateUnnamedRegistration` 입니다(null 만 거절). */
    template <typename T>
    [[nodiscard]] bool validateUnnamedRegistration( const T* pItem, const utf8* pWhat )
    {
        return validateUnnamedRegistration( pItem, pWhat, []( const T& )
        { return true; } );
    }

    namespace internal
    {
        /** @brief `RegistrationList` 이름 색인의 찾기 키입니다. 비교자에 상태가 없어 목록의 대소문자 규칙을 키에 싣는다. */
        struct RegistrationNameQuery
        {
            string_view _name;
            TextCase    _textCase;
        };
        /** @brief 이름 색인의 해시입니다. 대소문자를 늘 접어 해시해서 두 규칙 모두 같은 이름이면 같은 해시다. */
        struct RegistrationNameHash
        {
            using is_transparent = void;
            size_t operator()( string_view name ) const noexcept { return static_cast<size_t>( Hash::compute( name, TextCase::IgnoreCase ) ); }
            size_t operator()( const string& name ) const noexcept { return operator()( string_view{ name } ); }
            size_t operator()( const RegistrationNameQuery& query ) const noexcept { return operator()( query._name ); }
        };
        /** @brief 이름 색인의 비교자입니다. 넣기 · 빼기는 올릴 때 복사한 이름 그대로 비교하고, 찾기는 목록의 대소문자 규칙으로 비교한다. */
        struct RegistrationNameEqual
        {
            using is_transparent = void;
            bool operator()( const string& lhs, const string& rhs ) const noexcept { return lhs == rhs; }
            bool operator()( const string& lhs, const RegistrationNameQuery& rhs ) const noexcept { return StringUtil::equals( string_view{ lhs }, rhs._name, rhs._textCase ); }
        };
        /**
         * @brief `RegistrationList` 가 소유한 항목 하나입니다. 지우는 함수를 소유를 넘겨받을 때(`keepOwned`) 정해 둔다.
         * @details 목록 형식에 `unique_ptr<T>` 를 박으면 소유를 쓰지 않는 목록까지 T 가 완전한 객체 형식이어야 한다(불완전 형식 · `void` · 함수 형식 목록이 깨진다).
         */
        class RegistrationOwnedItem
        {
        public:
            using DestroyFunction = void ( * )( void* );

            RegistrationOwnedItem( void* pItem, DestroyFunction pDestroy )
                : _pItem{ pItem }
                , _pDestroy{ pDestroy }
            {
            }
            RegistrationOwnedItem( RegistrationOwnedItem&& other ) noexcept
                : _pItem{ other._pItem }
                , _pDestroy{ other._pDestroy }
            {
                other._pItem = nullptr;
            }
            RegistrationOwnedItem& operator=( RegistrationOwnedItem&& other ) noexcept
            {
                if ( this != &other )
                {
                    destroy();
                    _pItem       = other._pItem;
                    _pDestroy    = other._pDestroy;
                    other._pItem = nullptr;
                }
                return *this;
            }
            RegistrationOwnedItem( const RegistrationOwnedItem& )            = delete;
            RegistrationOwnedItem& operator=( const RegistrationOwnedItem& ) = delete;
            ~RegistrationOwnedItem() { destroy(); }

            const void* get() const { return _pItem; }

        private:
            void destroy();

        private:
            void*           _pItem;
            DestroyFunction _pDestroy;
        };

        inline void RegistrationOwnedItem::destroy()
        {
            if ( _pItem != nullptr )
                _pDestroy( _pItem );
            _pItem = nullptr;
        }
    } // namespace internal

    /**
     * @class RegistrationList
     * @brief 엔진 · 에디터 레지스트리가 같은 구조로 보관하는 목록입니다. 항목은 소유하지 않습니다(수명은 등록한 쪽).
     * @details 레지스트리마다 다시 짜기 쉬운 다섯 가지를 한 곳에 둡니다:
     *          - 중복 거절: 같은 객체는 한 번만 오르고(`AlreadyPresent`), 이름을 주면 같은 이름의 다른 객체를 거절합니다(`DuplicateName`).
     *          - 정렬: 등록 순서 또는 (순서 값, 이름). 빼기는 순서를 지킵니다.
     *          - 찾기: 이름으로(`findByName`) · 객체로(`contains`).
     *          - 훑기: `getItems()` 는 포인터만 든 연속 배열이라 훑는 쪽에 비용이 없습니다.
     *          - 이름 사본: 이름은 올릴 때 복사합니다. 모듈이 내려간 뒤에도 그 이름으로 알리거나 찾을 수 있고, 죽은 객체의 가상 함수를 묻지 않습니다.
     *
     *          저장소는 늘 `EngineMisc` 태그로 셉니다. 프로세스 정적 레지스트리는 기동 뒤에 오른 모듈(에디터 · 게임)이 등록하며 용량을 키우는데, 넣는 쪽 태그로
     *          세면 그 모듈이 내려간 뒤에도 커진 용량이 그 태그에 남습니다.
     *
     *          저장소는 기준선 때 블록으로 돌아갑니다. 종료 누수 보고는 창 안에서 태어나 살아 있는 블록을 셉니다. 기준선 뒤 넣기가 키울 때는 처음
     *          저장소를 보관하고(`keepStorageBeforeGrowth`), 빼기는 제자리에서 지우며 키운 뒤 오른 항목이 다 빠지면 보관한 저장소로 돌아가고(`returnToKeptStorage`) 비면
     *          놓습니다. 줄이려고 다시 잡지 않습니다 — 다시 잡으면 남은 항목이 창 안에서 태어난 새 블록으로 옮겨 갑니다(종료 때만 부르는 반납 함수도 없습니다).
     *
     *          만들어질 때 전역 열거에 오릅니다. 목록마다 이름을 하나 받고(`RegistrationListBase::getListName`), `RegistrationListBase::collect` 가 살아 있는
     *          목록의 이름 · 항목 수 · 항목 이름을 한곳에서 보여 줍니다. 복사 · 이동은 막혀 있으니 목록은 멤버나 함수 지역 정적으로 둡니다.
     *
     *          잠금은 들지 않습니다. 여러 스레드가 만지는 레지스트리(카메라 · 빛 · 모듈 언로드 리스너)는 자기 잠금 안에서 부릅니다 — 그 잠금이
     *          "가장 안쪽" 이라는 각자의 규칙을 그대로 지키게 하려는 것입니다.
     *
     *          구독으로 올리기(`addSubscribed`): 등록을 소유하는 구독을 목록이 낸다(안에 든 `SubscriptionList<T*>`). 구독이 풀리면 생성자로 받은 해제 함수가
     *          그 항목으로 불린다 — 목록은 잠금이 없으므로 빼기(`remove`)와 뒷정리(카메라 일련번호 · 컷 카메라, 리로드 함수 표)는 주인이 자기 잠금 안에서 한다.
     *          주인마다 두던 "구독 id → 주소" 되돌리기 · 목록 여럿의 id 를 한 해제 함수로 가르기를 대신한다(언리얼 `FDelegateHandle` 짝 대신 소유 구독 하나).
     *          목록이 사라지거나 비워지면(`clear`) 남은 구독은 무효가 된다. 항목 수가 많고 슬롯 인덱스로 O(1) 빼기를 하는 레지스트리(프리미티브 ·
     *          틱 · 콜라이더)는 이 구조가 아닙니다 — 그 주인은 `SubscriptionList<T*>` 를 직접 든다.
     * @tparam kDuplicatePolicy 겹친 이름을 `addLogged` · `addSubscribed` 가 어떻게 다루는지입니다. `add` 는 늘 `DuplicateName` 을 돌려준다(부른 쪽이 직접 다룬다).
     */
    template <typename T, DuplicateNamePolicy kDuplicatePolicy = DuplicateNamePolicy::Reject>
    class RegistrationList final : public RegistrationListBase
    {
    public:
        /** @brief 목록 저장소의 할당 태그입니다 — 올리는 쪽(모듈 · 기능)의 태그가 아니라 엔진 서비스의 몫이다. */
        static constexpr MemoryTag kMemoryTag = MemoryTag::EngineMisc;
        /** @brief `addSubscribed` 의 구독이 풀렸을 때 부르는 주인의 함수입니다. 주인이 자기 잠금 안에서 `remove` 하고 뒷정리한다. */
        using ReleaseFunction = typename SubscriptionList<T*>::ReleaseFunction;

        /**
         * @brief 등록 순서 · 이름 선택인 빈 목록입니다.
         * @param pListName 전역 열거(`RegistrationListBase::collect`)에 나오는 목록 이름입니다. 문자열 리터럴이어야 합니다.
         */
        explicit RegistrationList( const utf8* pListName )
            : RegistrationList( pListName, RegistrationOrder::Insertion, false )
        {
        }

        /**
         * @param pListName 전역 열거에 나오는 목록 이름입니다. 문자열 리터럴이어야 합니다.
         * @param order 늘어놓는 순서입니다.
         * @param bRequireName true 면 이름 없는 등록을 거절합니다(이름이 곧 id 인 목록).
         */
        RegistrationList( const utf8* pListName, RegistrationOrder order, bool bRequireName )
            : RegistrationList( pListName, order, bRequireName, TextCase::Exact )
        {
        }

        /**
         * @param pListName 전역 열거에 나오는 목록 이름입니다. 문자열 리터럴이어야 합니다.
         * @param order 늘어놓는 순서입니다.
         * @param bRequireName true 면 이름 없는 등록을 거절합니다(이름이 곧 id 인 목록).
         * @param nameCase 이름 찾기 · 중복 판정이 대소문자를 보는지입니다(콘솔 명령처럼 사람이 치는 이름은 `IgnoreCase`).
         */
        RegistrationList( const utf8* pListName, RegistrationOrder order, bool bRequireName, TextCase nameCase )
            : RegistrationList( pListName, order, bRequireName, nameCase, ReleaseFunction{} )
        {
        }

        /**
         * @brief 구독으로 올리는(`addSubscribed`) 등록 순서 · 이름 선택인 빈 목록입니다.
         * @param pListName 전역 열거에 나오는 목록 이름입니다. 문자열 리터럴이어야 합니다.
         * @param onRelease 구독이 풀리면 그 항목으로 부르는 주인의 함수입니다(주인이 `remove` 하고 뒷정리한다).
         */
        RegistrationList( const utf8* pListName, const ReleaseFunction& onRelease )
            : RegistrationList( pListName, RegistrationOrder::Insertion, false, TextCase::Exact, onRelease )
        {
        }

        ~RegistrationList() { unlink(); }

    private:
        RegistrationList( const utf8* pListName, RegistrationOrder order, bool bRequireName, TextCase nameCase, const ReleaseFunction& onRelease )
            : RegistrationListBase( pListName )
            , _listItem{}
            , _listName{}
            , _listOrder{}
            , _listKeptItem{}
            , _listKeptName{}
            , _listKeptOrder{}
            , _listShadowItem{}
            , _listShadowName{}
            , _listShadowOrder{}
            , _mapNameToItem{}
            , _mapKeptNameToItem{}
            , _order{ order }
            , _nameCase{ nameCase }
            , _generation{ 0 }
            , _removalGeneration{ 0 }
            , _bRequireName{ bRequireName }
            , _listOwned{}
            , _subscriptions{ onRelease.isBound() ? onRelease : SW_DELEGATE_METHOD( ReleaseFunction, &RegistrationList::removeReleased, this ) }
        {
        }

    public:
        /**
         * @brief 항목을 올립니다. 이름은 지금 복사합니다. 결과를 버릴 수 없습니다(`[[nodiscard]]`) — 거절을 로그로 남기기만 하려면 `addLogged` 를 씁니다.
         * @param name 찾기 · 중복 판정 · 정렬에 쓰는 이름입니다. 비어 있으면 이름으로 찾을 수 없고 이름 중복도 보지 않습니다.
         * @param order `ByOrderThenName` 목록에서 앞뒤를 정하는 값입니다(작을수록 앞).
         */
        [[nodiscard]] RegistrationResult add( T* pItem, string_view name = {}, int32 order = 0 ) { return addShadowing( pItem, name, order, RegistrationReloadScope::isActive() ); }

        /**
         * @brief 항목을 넘겨받아 `addLogged` 합니다. 올렸으면 목록이 소유하고, 빠질 때(`remove` · 구독 해제 · `clear` · 목록 소멸) 지운다. 거절된 항목은 여기서 지운다.
         * @details 값을 보관하는 표(연산 · 처리기 · 생성 함수)가 주인 쪽에 저장소를 따로 두지 않게 한다. 함수 포인터 · 구조체 값은 `make_unique` 로 감싸 넘긴다.
         */
        RegistrationResult addOwnedLogged( unique_ptr<T> pItem, const utf8* pWhat, string_view name = {}, int32 order = 0 )
        {
            const RegistrationResult result = addLogged( pItem.get(), pWhat, name, order );
            if ( result == RegistrationResult::Added )
                keepOwned( std::move( pItem ) );
            return result;
        }

        /** @brief `addOwnedLogged` 하고, 올렸으면 그 등록을 소유하는 구독을 돌려줍니다(풀리면 뺀다). 거절이면 빈 구독입니다. */
        [[nodiscard]] Subscription addOwnedSubscribed( unique_ptr<T> pItem, const utf8* pWhat, string_view name = {}, int32 order = 0 )
        {
            T* const pRaw = pItem.get();
            if ( addOwnedLogged( std::move( pItem ), pWhat, name, order ) != RegistrationResult::Added )
                return {};
            return _subscriptions.issue( pRaw );
        }

        /**
         * @brief 항목을 넘겨받아 올리고 그 등록을 소유하는 구독을 돌려줍니다. 같은 이름이 있으면 앞 항목을 그림자로 두고 바꿉니다(나중 것이 이긴다).
         * @details 리로드 대체(`RegistrationReloadScope`)와 같은 길이다. 구독이 풀리면 항목을 뺀다(`remove`). 지금 항목이면 그 이름의 가장 나중 그림자가 돌아오고
         *          (엔진 기본을 덮은 게임 값이 풀리면 기본으로), 그림자였으면 그 그림자만 버린다. 빈 이름 · 빈 항목은 공용 거절 로그를 남기고 빈 구독이다.
         * @param pWhat 로그에 나오는 등록 대상의 영문 이름입니다. 문자열 리터럴이어야 합니다.
         */
        [[nodiscard]] Subscription addOverride( unique_ptr<T> pItem, const utf8* pWhat, string_view name, int32 order = 0 )
        {
            T* const                 pRaw   = pItem.get();
            const RegistrationResult result = addShadowing( pRaw, name, order, true );
            reportRegistrationRejected( result, pWhat, name, nullptr, kDuplicatePolicy );
            if ( result != RegistrationResult::Added )
                return {};
            keepOwned( std::move( pItem ) );
            return _subscriptions.issue( pRaw );
        }

    private:
        /** @brief `add` 의 본문입니다. @p bReplace 면 같은 이름의 항목을 그림자로 두고 바꾼다(리로드 대체 · `addOverride`). */
        [[nodiscard]] RegistrationResult addShadowing( T* pItem, string_view name, int32 order, bool bReplace )
        {
            const ScopedMemoryTag memoryScope{ kMemoryTag };
            if ( pItem == nullptr )
                return RegistrationResult::NullItem;
            if ( contains( pItem ) )
                return RegistrationResult::AlreadyPresent;
            if ( name.empty() )
            {
                if ( _bRequireName )
                    return RegistrationResult::EmptyName;
            }
            else if ( findByName( name ) != nullptr )
            {
                if ( bReplace == false )
                    return RegistrationResult::DuplicateName;
                replaceByName( pItem, name, order );
                ++_generation;
                return RegistrationResult::Added;
            }

            size_t insertIndex = _listItem.size();
            if ( _order == RegistrationOrder::ByOrderThenName )
            {
                insertIndex = 0;
                while ( insertIndex < _listItem.size() && isBefore( _listOrder[insertIndex], _listName[insertIndex], order, name ) )
                {
                    ++insertIndex;
                }
            }
            keepStorageBeforeGrowth();
            _listItem.insert( _listItem.begin() + static_cast<ptrdiff_t>( insertIndex ), pItem );
            _listName.insert( _listName.begin() + static_cast<ptrdiff_t>( insertIndex ), string( name ) );
            _listOrder.insert( _listOrder.begin() + static_cast<ptrdiff_t>( insertIndex ), order );
            indexName( name, pItem );
            ++_generation;
            return RegistrationResult::Added;
        }

        /** @brief 올린 항목의 소유를 넘겨받습니다(`addOwnedLogged` · `addOverride`). */
        void keepOwned( unique_ptr<T> pItem )
        {
            const ScopedMemoryTag memoryScope{ kMemoryTag };
            // 지우는 함수는 여기서 정한다 — 소유를 넘기는 자리라 T 가 완전한 객체 형식이다.
            _listOwned.emplace_back( pItem.release(), []( void* pOwned )
            { default_delete<T>{}( static_cast<T*>( pOwned ) ); } );
        }

        /** @brief 목록이 소유한 항목이면 지웁니다. 목록에서 뺀 뒤에 부른다. 객체가 아닌 항목(함수 형식)은 소유할 수 없어 볼 것이 없다. */
        void destroyOwned( const T* pItem )
        {
            if constexpr ( std::is_object_v<T> )
            {
                for ( size_t index = 0; index < _listOwned.size(); ++index )
                {
                    if ( _listOwned[index].get() != static_cast<const void*>( pItem ) )
                        continue;
                    VectorUtil::removeAt( _listOwned, index );
                    if ( _listOwned.empty() )
                        _listOwned.shrink_to_fit();
                    return;
                }
            }
            else
            {
                (void)pItem;
            }
        }

        /** @brief 해제 함수를 받지 않은 목록의 구독 해제입니다. 그 항목을 뺀다. */
        void removeReleased( T* pItem ) { (void)remove( pItem ); }

    public:
        /**
         * @brief `add` 하고 거절되면(`DuplicateName` · `EmptyName` · `NullItem`) 공용 오류 로그를 남깁니다. 레지스트리는 거절 문구를 따로 쓰지 않습니다.
         * @param pWhat 로그에 나오는 등록 대상의 영문 이름입니다. 문자열 리터럴이어야 합니다.
         */
        RegistrationResult addLogged( T* pItem, const utf8* pWhat, string_view name = {}, int32 order = 0 )
        {
            const RegistrationResult result = add( pItem, name, order );
            // 겹친 이름이면 먼저 오른 항목을 넘긴다 — 두 정적 등록의 자리를 함께 찍는다.
            reportRegistrationRejected( result, pWhat, name, result == RegistrationResult::DuplicateName ? static_cast<const void*>( findByName( name ) ) : nullptr, kDuplicatePolicy );
            return result;
        }

        /**
         * @brief 그 객체가 올라 있으면 뺍니다(남은 것의 순서는 그대로). 뺐으면 true 입니다. 같은 이름의 다른 객체는 건드리지 않습니다.
         * @details 제자리에서 지우고 새로 할당하지 않습니다. 키우기 전 저장소를 보관 중이고 남은 항목이 모두 그 안에 있으면 그리로 돌아가고(`returnToKeptStorage`),
         *          비면 저장소를 놓습니다(`releaseEmptyStorage`). 빼기는 모듈 언로드 · 컴포넌트 소멸에서 오는데, 남은 항목을 새 저장소로 옮기면 그 저장소가 누수 창
         *          안에서 태어나 종료 보고에 남습니다(누수는 창 안에서 태어난 블록으로 잰다).
         */
        [[nodiscard]] bool remove( const T* pItem )
        {
            const optional<size_t> foundIndex = findIndex( pItem );
            if ( foundIndex.has_value() == false )
            {
                const bool bDroppedShadow = dropShadow( pItem );
                if ( bDroppedShadow )
                {
                    releaseEmptyStorage();
                    _removalGeneration.fetch_add( 1, std::memory_order_acq_rel );
                    destroyOwned( pItem );
                }
                return bDroppedShadow;
            }
            const size_t index = *foundIndex;
            const string name  = _listName[index];
            VectorUtil::removeAt( _listItem, index );
            VectorUtil::removeAt( _listName, index );
            VectorUtil::removeAt( _listOrder, index );
            if ( name.empty() == false )
                (void)_mapNameToItem.erase( name ); // 이름은 목록 안에서 하나라 이 줄이 그 항목이다
            restoreShadow( name );
            returnToKeptStorage();
            releaseEmptyStorage();
            ++_generation;
            _removalGeneration.fetch_add( 1, std::memory_order_acq_rel );
            destroyOwned( pItem );
            return true;
        }

        /**
         * @brief `addLogged` 하고, 올렸으면 그 등록을 소유하는 구독을 돌려줍니다. 거절(`AlreadyPresent` 포함 — 먼저 받은 구독이 쥔다)이면 빈 구독입니다.
         * @details 구독이 풀리면 생성자로 받은 해제 함수가 그 항목으로 불린다(해제 함수를 받은 생성자로 만든 목록만 쓴다). 올린 뒤의 뒷일(일련번호 · 리로드 함수)은
         *          구독이 살아 있는지(`isActive`)로 갈라 주인이 한다.
         * @param pWhat 로그에 나오는 등록 대상의 영문 이름입니다. 문자열 리터럴이어야 합니다.
         */
        [[nodiscard]] Subscription addSubscribed( T* pItem, const utf8* pWhat, string_view name = {}, int32 order = 0 )
        {
            if ( addLogged( pItem, pWhat, name, order ) != RegistrationResult::Added )
                return {};
            return _subscriptions.issue( pItem );
        }

        /** @brief 모두 제거합니다(그림자도). 저장소와 소유한 항목도 해제합니다. `addSubscribed` 의 구독은 무효가 됩니다(해제 함수는 부르지 않는다). */
        void clear()
        {
            _subscriptions.detachAll();
            _listOwned         = vector<internal::RegistrationOwnedItem>{};
            _listItem          = vector<T*>{};
            _listName          = vector<string>{};
            _listOrder         = vector<int32>{};
            _listKeptItem      = vector<T*>{};
            _listKeptName      = vector<string>{};
            _listKeptOrder     = vector<int32>{};
            _listShadowItem    = vector<T*>{};
            _listShadowName    = vector<string>{};
            _listShadowOrder   = vector<int32>{};
            _mapNameToItem     = NameIndex{};
            _mapKeptNameToItem = NameIndex{};
            ++_generation;
            _removalGeneration.fetch_add( 1, std::memory_order_acq_rel );
        }

        /** @brief 그 객체가 올라 있는지 봅니다. */
        bool contains( const T* pItem ) const { return findIndex( pItem ).has_value(); }

    private:
        /**
         * @brief 다음 넣기가 저장소를 다시 잡을 참이면, 지금 저장소를 놓지 않고 보관한 채 두 배 크기의 사본으로 옮깁니다. 이미 보관 중이면 보통대로 키웁니다.
         * @details 프로세스 정적 레지스트리는 기동 뒤에 오르는 모듈(에디터 · 게임)의 정적 등록과 실행 중에 생기는 인스턴스(Undo 스택)가 키웁니다. 키운 저장소는
         *          누수 창 안에서 태어나 프로세스 끝까지 살아 종료 보고에 남습니다. 처음 저장소를 들고 있다가 키운 뒤 오른 항목이 다 빠지면 그리로 돌아갑니다
         *          (`returnToKeptStorage`). 이름은 옮기지 않고 복사합니다 — 보관한 이름 · Debug STL 프록시가 처음 블록 그대로 남아야 합니다. 보관하는 동안 처음
         *          저장소만큼 더 씁니다. 기준선을 잡은 뒤(`RegistrationListBase::isStorageKeptOnGrowth`)에만 보관합니다 — 그 전에 보관하면 정적 초기화의 첫 키우기
         *          (항목 하나 → 둘) 블록을 들고 있게 되어 돌아갈 일이 없다.
         */
        void keepStorageBeforeGrowth()
        {
            const bool bGrowsNext   = _listItem.empty() == false && _listItem.size() == _listItem.capacity();
            const bool bKeepsBefore = isStorageKeptOnGrowth() && _listKeptItem.capacity() == 0; // 기준선 뒤이고 아직 보관한 것이 없다
            if ( bGrowsNext == false || bKeepsBefore == false )
                return;
            _listKeptItem.swap( _listItem );
            _listKeptName.swap( _listName );
            _listKeptOrder.swap( _listOrder );
            const size_t grownCapacity = _listKeptItem.size() * 2;
            _listItem.reserve( grownCapacity );
            _listName.reserve( grownCapacity );
            _listOrder.reserve( grownCapacity );
            _listItem.assign( _listKeptItem.begin(), _listKeptItem.end() );
            _listName.assign( _listKeptName.begin(), _listKeptName.end() );
            _listOrder.assign( _listKeptOrder.begin(), _listKeptOrder.end() );
            // 이름 색인도 같은 때 보관한다. 목록 저장소와 함께 처음 블록으로 돌아가야 종료 보고에 남지 않는다.
            _mapKeptNameToItem = std::move( _mapNameToItem );
            _mapNameToItem     = NameIndex{};
            if ( _mapKeptNameToItem.empty() == false )
            {
                _mapNameToItem.reserve( grownCapacity );
                for ( const auto& nameItem : _mapKeptNameToItem )
                {
                    (void)_mapNameToItem.insert( nameItem );
                }
            }
        }

        /**
         * @brief 보관한 처음 저장소가 있고 남은 항목이 모두 그 안에 같은 순서로 있으면, 처음 저장소에서 빠진 것만 제자리에서 지우고 그리로 돌아갑니다. 키운 사본은 놓습니다.
         * @details 보관한 뒤 오른 항목이 하나라도 남았으면 그대로 둡니다(다음 빼기에서 다시 봅니다). 빼기 · 정렬 넣기는 남은 항목의 앞뒤를 바꾸지 않으므로
         *          두 목록을 한 번 나란히 훑어 봅니다. 같은 항목은 객체 · 이름 · 정렬 값이 모두 같아야 합니다(지워진 객체 자리에 새 객체가 다른 이름으로 오를 수 있다).
         */
        void returnToKeptStorage()
        {
            if ( _listKeptItem.capacity() == 0 )
                return;
            size_t keptIndex = 0;
            for ( size_t index = 0; index < _listItem.size(); ++index )
            {
                while ( keptIndex < _listKeptItem.size() && isSameEntry( keptIndex, index ) == false )
                {
                    ++keptIndex;
                }
                if ( keptIndex == _listKeptItem.size() )
                    return; // 보관한 뒤에 오른 항목이 남았다
                ++keptIndex;
            }

            size_t writeIndex = 0;
            keptIndex         = 0;
            for ( size_t index = 0; index < _listItem.size(); ++index )
            {
                while ( isSameEntry( keptIndex, index ) == false )
                {
                    eraseKeptName( keptIndex );
                    ++keptIndex;
                }
                if ( writeIndex != keptIndex )
                {
                    _listKeptItem[writeIndex]  = _listKeptItem[keptIndex];
                    _listKeptName[writeIndex]  = std::move( _listKeptName[keptIndex] );
                    _listKeptOrder[writeIndex] = _listKeptOrder[keptIndex];
                }
                ++writeIndex;
                ++keptIndex;
            }
            for ( ; keptIndex < _listKeptItem.size(); ++keptIndex )
            {
                eraseKeptName( keptIndex );
            }
            _listKeptItem.erase( _listKeptItem.begin() + static_cast<ptrdiff_t>( writeIndex ), _listKeptItem.end() );
            _listKeptName.erase( _listKeptName.begin() + static_cast<ptrdiff_t>( writeIndex ), _listKeptName.end() );
            _listKeptOrder.erase( _listKeptOrder.begin() + static_cast<ptrdiff_t>( writeIndex ), _listKeptOrder.end() );
            _listItem.swap( _listKeptItem );
            _listName.swap( _listKeptName );
            _listOrder.swap( _listKeptOrder );
            _listKeptItem      = vector<T*>{};
            _listKeptName      = vector<string>{};
            _listKeptOrder     = vector<int32>{};
            _mapNameToItem     = std::move( _mapKeptNameToItem );
            _mapKeptNameToItem = NameIndex{};
        }

        /** @brief 보관한 저장소에서 빠질 @p keptIndex 번째 이름을 보관한 색인에서 뺍니다(지우기는 할당하지 않는다). */
        void eraseKeptName( size_t keptIndex )
        {
            if ( _listKeptName[keptIndex].empty() == false )
                (void)_mapKeptNameToItem.erase( _listKeptName[keptIndex] );
        }

        /** @brief 보관한 저장소의 @p keptIndex 번째와 지금 목록의 @p index 번째가 같은 등록인지 봅니다(객체 · 이름 · 정렬 값). */
        bool isSameEntry( size_t keptIndex, size_t index ) const
        {
            return _listKeptItem[keptIndex] == _listItem[index] && _listKeptOrder[keptIndex] == _listOrder[index] && _listKeptName[keptIndex] == _listName[index];
        }

        /**
         * @brief 빈 목록 · 빈 그림자의 저장소를 놓습니다. 남은 항목이 있으면 아무것도 하지 않습니다 — 줄이려고 다시 잡지 않습니다.
         * @details 줄이는 재할당은 남은 항목(대개 기동 전에 오른 등록)을 창 안에서 태어난 새 블록으로 옮겨 종료 누수 보고에 "늘었다" 고 남깁니다.
         *          Debug STL 은 옮긴 문자열마다 프록시도 새로 잡습니다. 놓기만 하면 새 블록이 생기지 않습니다.
         */
        void releaseEmptyStorage()
        {
            if ( _listItem.empty() )
            {
                _listItem.shrink_to_fit();
                _listName.shrink_to_fit();
                _listOrder.shrink_to_fit();
                _mapNameToItem = NameIndex{};
            }
            if ( _listShadowItem.empty() )
            {
                _listShadowItem.shrink_to_fit();
                _listShadowName.shrink_to_fit();
                _listShadowOrder.shrink_to_fit();
            }
        }

    public:
        /** @brief 올릴 때 복사한 이름으로 찾습니다(이름 색인 한 번). 없거나 이름이 비었으면 nullptr 입니다. */
        T* findByName( string_view name ) const
        {
            if ( name.empty() )
                return nullptr;
            const auto found = ContainerUtil::find( _mapNameToItem, makeNameQuery( name ) );
            return found != _mapNameToItem.end() ? found->second : nullptr;
        }

        /** @brief 올라 있는 항목 수입니다. */
        uint32 getCount() const override { return static_cast<uint32>( _listItem.size() ); }
        /** @brief 순서대로 index 번째 항목입니다. */
        T* getAt( uint32 index ) const { return _listItem[index]; }
        /** @brief index 번째 항목을 올릴 때 복사한 이름입니다(없으면 빈 글). */
        const string& getNameAt( uint32 index ) const override { return _listName[index]; }
        /** @brief 항목을 올릴 때 복사한 이름을 순서대로 이은 글입니다(모르는 이름 오류에 보인다). */
        [[nodiscard]] string joinNames( string_view separator = ", " ) const { return StringUtil::join( _listName, separator ); }
        /** @brief 항목 전부(순서대로)입니다. 소유하지 않습니다. */
        const vector<T*>& getItems() const { return _listItem; }
        /**
         * @brief 목록이 바뀔 때마다(올리기 · 리로드 대체 · 빼기 · 비우기) 오르는 번호입니다. 목록에서 만든 값을 들고 있는 쪽이 앞에 본 번호와 비교해 다시 만들 때를 안다.
         * @details 바뀜을 전역 신호로 알리지 않는다 — 알림은 등록자의 정적 초기화 · 모듈 언로드 중에 불려 받는 쪽이 아직(또는 이미) 없을 수 있다. 번호는 받는 쪽이 자기 때에 본다
         *          (언리얼은 모듈 변경 델리게이트를 방송하지만, 여기서는 정적 등록 중의 방송을 받을 쪽이 없을 수 있어 읽는 쪽이 비교한다).
         */
        uint32 getGeneration() const { return _generation; }
        /**
         * @brief 항목이 빠질 때마다(빼기 · 그림자 버리기 · 비우기) 오르는 번호입니다. 잠금 없이 읽는다.
         * @details 항목 포인터를 들고 있는 쪽(컴파일한 동작 · 조건식)이 앞에 본 번호와 다르면 그 항목이 아직 있는지(`contains`, 잠금 아래) 본다 — 올리기는 든 포인터를
         *          무효로 만들지 않아 세지 않는다. 배포 빌드는 정적 등록만 하고 빼지 않아 늘 0 이다.
         */
        uint32 getRemovalGeneration() const { return _removalGeneration.load( std::memory_order_acquire ); }

    private:
        [[nodiscard]] optional<size_t> findIndex( const T* pItem ) const { return VectorUtil::findIndex( _listItem, pItem ); }

        /** @brief 같은 이름의 올라 있는 항목을 @p pItem 으로 바꿉니다(제자리). 바뀐 옛 항목은 그림자로 보관합니다(`RegistrationReloadScope`). */
        void replaceByName( T* pItem, string_view name, int32 order )
        {
            for ( size_t index = 0; index < _listItem.size(); ++index )
            {
                if ( StringUtil::equals( string_view{ _listName[index] }, name, _nameCase ) == false )
                    continue;
                _listShadowItem.push_back( _listItem[index] );
                _listShadowName.push_back( _listName[index] );
                _listShadowOrder.push_back( _listOrder[index] );
                _listItem[index]  = pItem;
                _listOrder[index] = order;
                indexName( _listName[index], pItem );
                return;
            }
        }

        internal::RegistrationNameQuery makeNameQuery( string_view name ) const { return { name, _nameCase }; }

        /**
         * @brief 이름 @p name 이 @p pItem 을 가리키게 색인에 적습니다. 빈 이름은 적지 않습니다.
         * @details 색인은 목록 저장소가 커질 때만 함께 커진다(용량을 목록 용량에 맞춘다). 따로 커지면 기준선 뒤에 태어난 버킷이 돌아갈 곳 없이 종료 보고에 남는다.
         */
        void indexName( string_view name, T* pItem )
        {
            if ( name.empty() )
                return;
            _mapNameToItem.reserve( _listItem.capacity() );
            (void)_mapNameToItem.insert_or_assign( string( name ), pItem );
        }

        /** @brief 그림자에 있던 항목을 버립니다(옛 이미지가 내려가며 뺐다). 있었으면 true 입니다. */
        bool dropShadow( const T* pItem )
        {
            for ( size_t index = _listShadowItem.size(); index > 0; --index )
            {
                if ( _listShadowItem[index - 1] != pItem )
                    continue;
                eraseShadow( index - 1 );
                return true;
            }
            return false;
        }

        /** @brief 올라 있던 항목이 제거됐고 그 이름의 그림자가 있으면 가장 나중 것을 복원합니다(새 이미지가 취소돼 옛 등록이 돌아온다). */
        void restoreShadow( const string& name )
        {
            for ( size_t index = _listShadowItem.size(); index > 0; --index )
            {
                if ( StringUtil::equals( string_view{ _listShadowName[index - 1] }, string_view{ name }, _nameCase ) == false )
                    continue;
                T*           pItem       = _listShadowItem[index - 1];
                const int32  shadowOrder = _listShadowOrder[index - 1];
                const string shadowName  = _listShadowName[index - 1];
                eraseShadow( index - 1 );
                keepStorageBeforeGrowth();
                size_t insertIndex = _listItem.size();
                if ( _order == RegistrationOrder::ByOrderThenName )
                {
                    insertIndex = 0;
                    while ( insertIndex < _listItem.size() && isBefore( _listOrder[insertIndex], _listName[insertIndex], shadowOrder, shadowName ) )
                    {
                        ++insertIndex;
                    }
                }
                _listItem.insert( _listItem.begin() + static_cast<ptrdiff_t>( insertIndex ), pItem );
                _listName.insert( _listName.begin() + static_cast<ptrdiff_t>( insertIndex ), shadowName );
                _listOrder.insert( _listOrder.begin() + static_cast<ptrdiff_t>( insertIndex ), shadowOrder );
                indexName( shadowName, pItem );
                return;
            }
        }

        void eraseShadow( size_t index )
        {
            VectorUtil::removeAt( _listShadowItem, index );
            VectorUtil::removeAt( _listShadowName, index );
            VectorUtil::removeAt( _listShadowOrder, index );
        }

        /** @brief (lhsOrder, lhsName) 가 (rhsOrder, rhsName) 보다 앞이면 true 입니다. */
        static bool isBefore( int32 lhsOrder, const string& lhsName, int32 rhsOrder, string_view rhsName )
        {
            if ( lhsOrder != rhsOrder )
                return lhsOrder < rhsOrder;
            return string_view{ lhsName } < rhsName;
        }

    private:
        using NameIndex = unordered_map<string, T*, internal::RegistrationNameHash, internal::RegistrationNameEqual>;

        vector<T*>                              _listItem;          ///< 항목(순서대로). 훑기가 이것만 읽는다
        vector<string>                          _listName;          ///< 항목마다 올릴 때 복사한 이름(같은 인덱스)
        vector<int32>                           _listOrder;         ///< 항목마다 정렬 값(같은 인덱스)
        vector<T*>                              _listKeptItem;      ///< 키우기 전 저장소(`keepStorageBeforeGrowth`). 보관 중이 아니면 비고 용량도 없다
        vector<string>                          _listKeptName;      ///< 키우기 전 저장소의 이름
        vector<int32>                           _listKeptOrder;     ///< 키우기 전 저장소의 정렬 값
        vector<T*>                              _listShadowItem;    ///< 리로드의 교체 등록에 이름을 내준 옛 항목(옛 이미지가 내려갈 때까지 보관)
        vector<string>                          _listShadowName;    ///< 그림자 항목의 이름
        vector<int32>                           _listShadowOrder;   ///< 그림자 항목의 정렬 값
        NameIndex                               _mapNameToItem;     ///< 이름 → 항목(빈 이름은 없다). `findByName` 이 한 번 찾는다
        NameIndex                               _mapKeptNameToItem; ///< 키우기 전 저장소의 이름 색인(`_listKeptItem` 과 같은 때 보관한다)
        RegistrationOrder                       _order;             ///< 늘어놓는 순서
        TextCase                                _nameCase;          ///< 이름 비교가 대소문자를 보는지
        uint32                                  _generation;        ///< `getGeneration`
        atomic<uint32>                          _removalGeneration; ///< `getRemovalGeneration`
        uint8                                   _bRequireName : 1;  ///< 이름 없는 등록을 거절하는지
        vector<internal::RegistrationOwnedItem> _listOwned;         ///< 목록이 소유한 항목(`addOwnedLogged` · `addOverride`). 순서 없음
        /** @brief `addSubscribed` 가 낸 구독입니다. 맨 끝 멤버라 먼저 사라져 남은 구독을 무효화한다. */
        SubscriptionList<T*> _subscriptions;
    };
} // namespace sw

namespace sw
{
    /**
     * @class LockedRegistrationListBase
     * @brief 항목 형식을 모르고 "그 항목이 아직 올라 있는가" 를 묻는 면입니다 — 항목이 만든 값을 쥔 쪽(`RegisteredParams`)이 항목 형식마다의 함수 표 없이 묻는다.
     */
    class LockedRegistrationListBase
    {
    public:
        LockedRegistrationListBase( const LockedRegistrationListBase& )            = delete;
        LockedRegistrationListBase& operator=( const LockedRegistrationListBase& ) = delete;

        /** @brief 항목이 빠질 때만 오르는 번호입니다(잠금 없이 읽는다). */
        virtual uint32 getRemovalGeneration() const = 0;
        /** @brief 그 주소의 항목이 지금 올라 있는지입니다(잠금 · 훑기 — 번호가 바뀐 뒤에만 부른다). */
        virtual bool containsAddress( const void* pItem ) const = 0;

    protected:
        LockedRegistrationListBase()  = default;
        ~LockedRegistrationListBase() = default;
    };

    /**
     * @class LockedRegistrationList
     * @brief 자기 잠금을 든 `RegistrationList` 입니다. 모듈 로더 스레드의 정적 등록자와 런타임 조회가 겹치는 정적 등록 표(로컬 저장 바닥 · SQL 드라이버)가 쓴다.
     * @details 표마다 "잠금 + 목록 + 함수 정적 홀더" 를 손으로 짜던 것을 한 벌로 둔다 — 잠금이 목록 옆에 있어야 둘이 함께 정적 초기화 순서를 타지 않는다.
     *          목록은 `withLock` 안에서만 만진다(잠금이 "가장 안쪽" — 람다 안에서 다른 잠금을 잡지 않는다). 함수 정적으로 둘 때는 `SW_DEFINE_LOCKED_REGISTRATION_LIST`.
     * @tparam kDuplicatePolicy 안의 `RegistrationList` 의 겹침 정책입니다.
     */
    template <typename T, DuplicateNamePolicy kDuplicatePolicy = DuplicateNamePolicy::Reject>
    class LockedRegistrationList final : public LockedRegistrationListBase
    {
    public:
        /** @brief 인자는 `RegistrationList` 생성자 인자(목록 이름 · 순서 · 이름 필수 · 대소문자)입니다. */
        template <typename... TArgs>
        explicit LockedRegistrationList( TArgs&&... args )
            : LockedRegistrationListBase{}
            , _mutex{}
            , _list{ std::forward<TArgs>( args )... }
        {
        }

        LockedRegistrationList( const LockedRegistrationList& )            = delete;
        LockedRegistrationList& operator=( const LockedRegistrationList& ) = delete;

        /** @brief 잠금을 잡고 @p function( RegistrationList<T>& ) 을 부릅니다. 그 반환값을 돌려줍니다. */
        template <typename TFunction>
        decltype( auto ) withLock( TFunction&& function )
        {
            ScopedLock<mutex> lock{ _mutex };
            return function( _list );
        }

        /** @brief 잠금을 잡고 @p function( const RegistrationList<T>& ) 을 부릅니다. */
        template <typename TFunction>
        decltype( auto ) withLock( TFunction&& function ) const
        {
            ScopedLock<mutex> lock{ _mutex };
            return function( static_cast<const RegistrationList<T, kDuplicatePolicy>&>( _list ) );
        }

        // ---- 잠금을 잡고 목록 함수 하나를 부르는 판 ----
        // 등록 · 해제 · 찾기가 저마다 "잠금 + 목록 호출 하나" 인 표(동작 · 조건 · 존 모듈 · 드라이버)가 람다를 함수마다 적지 않게 한다. 한 잠금 안에서 여러 단계를
        // 하면 `withLock` 을 쓴다 — `withLock` 의 람다 안에서 이 판을 부르면 같은 잠금을 다시 잡아 멈춘다.

        /** @brief 잠금을 잡고 `RegistrationList::add` 하고, 거절 로그는 놓은 뒤에 남깁니다(`RegistrationList::addLogged` 와 같은 글). */
        RegistrationResult addLogged( T* pItem, const utf8* pWhat, string_view name = {}, int32 order = 0 )
        {
            RegistrationResult result{ RegistrationResult::NullItem };
            const void*        pFirst{ nullptr };
            {
                ScopedLock<mutex> lock{ _mutex };
                result = _list.add( pItem, name, order );
                if ( result == RegistrationResult::DuplicateName )
                    pFirst = _list.findByName( name );
            }
            reportRegistrationRejected( result, pWhat, name, pFirst, kDuplicatePolicy ); // 로그는 잠금 밖이다(잎 잠금)
            return result;
        }
        /** @brief 잠금을 잡고 `RegistrationList::remove` 합니다. */
        [[nodiscard]] bool remove( const T* pItem )
        {
            ScopedLock<mutex> lock{ _mutex };
            return _list.remove( pItem );
        }
        /** @brief 잠금을 잡고 `RegistrationList::contains` 를 봅니다. */
        bool contains( const T* pItem ) const
        {
            ScopedLock<mutex> lock{ _mutex };
            return _list.contains( pItem );
        }
        /** @brief 잠금을 잡고 `RegistrationList::findByName` 합니다. 돌려준 항목의 수명은 등록한 쪽이 지킨다(잠금 밖에서 쓴다). */
        T* findByName( string_view name ) const
        {
            ScopedLock<mutex> lock{ _mutex };
            return _list.findByName( name );
        }
        /** @brief 잠금을 잡고 올라 있는 이름을 순서대로 @p outListName 뒤에 붙입니다(편집기의 고르기 목록). */
        void collectNames( vector<string>& outListName ) const
        {
            ScopedLock<mutex> lock{ _mutex };
            for ( uint32 index = 0; index < _list.getCount(); ++index )
            {
                outListName.push_back( _list.getNameAt( index ) );
            }
        }
        /** @brief 잠금을 잡고 올라 있는 이름을 순서대로 @p separator 로 이은 글입니다(모르는 이름 오류에 보인다). */
        string joinNames( string_view separator = ", " ) const
        {
            ScopedLock<mutex> lock{ _mutex };
            return _list.joinNames( separator );
        }
        /** @brief `RegistrationList::getRemovalGeneration` 입니다. 잠금 없이 읽는다 — 빠질 때만 오른다. */
        uint32 getRemovalGeneration() const override { return _list.getRemovalGeneration(); }
        bool   containsAddress( const void* pItem ) const override { return contains( static_cast<const T*>( pItem ) ); }

    private:
        mutable mutex                         _mutex;
        RegistrationList<T, kDuplicatePolicy> _list;
    };

    /**
     * @class LockedRegistrationListWithRejected
     * @brief 본 목록과, 본 목록이 받지 못한 항목을 담는 거절 목록을 한 잠금 · 한 객체에 든 정적 등록 표입니다(`AssetTypeRegistry`).
     * @details 등록자를 내리면 거절 목록의 항목을 본 목록에 다시 올리므로 두 목록의 수명이 엮인다. 두 목록을 따로 함수 정적으로 두면 먼저 선 쪽이 늦게 죽어서,
     *          거절 목록이 나중에 서면 프로세스 끝에 등록자가 죽은 거절 목록을 훑는다(ASan heap-use-after-free). 한 객체의 멤버로 두면 함께 서고 함께 죽는다.
     *          두 목록은 `withLock` 안에서만 만진다.
     */
    template <typename T>
    class LockedRegistrationListWithRejected final
    {
    public:
        /**
         * @param pRejectedListName 거절 목록이 전역 열거에 나오는 이름입니다. 문자열 리터럴이어야 합니다.
         * @param args 본 목록의 `RegistrationList` 생성자 인자(목록 이름 · 순서 · 이름 필수 · 대소문자)입니다.
         */
        template <typename... TArgs>
        explicit LockedRegistrationListWithRejected( const utf8* pRejectedListName, TArgs&&... args )
            : _mutex{}
            , _list{ std::forward<TArgs>( args )... }
            , _listRejected{ pRejectedListName }
        {
        }

        LockedRegistrationListWithRejected( const LockedRegistrationListWithRejected& )            = delete;
        LockedRegistrationListWithRejected& operator=( const LockedRegistrationListWithRejected& ) = delete;

        /** @brief 잠금을 잡고 @p function( 본 목록, 거절 목록 ) 을 부릅니다. 그 반환값을 돌려줍니다. */
        template <typename TFunction>
        decltype( auto ) withLock( TFunction&& function )
        {
            ScopedLock<mutex> lock{ _mutex };
            return function( _list, _listRejected );
        }

        /** @brief 잠금을 잡고 @p function( const 본 목록, const 거절 목록 ) 을 부릅니다. */
        template <typename TFunction>
        decltype( auto ) withLock( TFunction&& function ) const
        {
            ScopedLock<mutex> lock{ _mutex };
            return function( static_cast<const RegistrationList<T>&>( _list ), static_cast<const RegistrationList<T>&>( _listRejected ) );
        }

        /** @brief 잠금을 잡고 본 목록에서 `RegistrationList::findByName` 합니다. */
        T* findByName( string_view name ) const
        {
            ScopedLock<mutex> lock{ _mutex };
            return _list.findByName( name );
        }

    private:
        mutable mutex       _mutex;
        RegistrationList<T> _list;
        RegistrationList<T> _listRejected;
    };
} // namespace sw

namespace sw
{
    /**
     * @class StaticRegistrarSite
     * @brief 정적 등록자(`StaticRegistrar`)의 자리(파일 · 줄)와 살아 있는 등록자 사슬입니다 — 겹친 이름을 알릴 때 먼저 오른 등록과 지금 등록의 자리를 함께 찾는다.
     * @details 노드는 등록자 자신이라 할당이 없고, 사슬 머리 · 잠금은 상수 초기화다(다른 TU · DLL 의 정적 초기화 · 모듈 언로드 중에도 안전하다 — `RegistrationListBase` 와 같은 모양).
     *          "올리는 중" 자리는 스레드마다다 — 정적 초기화와 모듈 등록은 이미지를 올리는 스레드에서 돈다.
     *          모듈 이미지를 올리는 동안(`ModuleImageLoadScope`) 만든 등록자는 모듈 객체 사슬에 달려 모듈 등록이 붙이고 뗀다(`ModuleObjectAttachStage::BeforeTypes`).
     */
    class SW_API StaticRegistrarSite : public ModuleObjectRegistrar
    {
    public:
        StaticRegistrarSite( const StaticRegistrarSite& )            = delete;
        StaticRegistrarSite& operator=( const StaticRegistrarSite& ) = delete;

        /** @brief 이 스레드가 지금 올리는 중인 정적 등록자의 자리입니다. 올리는 중이 아니면(실행 중 손으로 부른 등록) 빈 값입니다. */
        [[nodiscard]] static optional<SourceLocation> findActiveRegistrationSite();
        /** @brief 항목 @p pItem 을 올린 살아 있는 정적 등록자의 자리입니다(사본). 없으면 빈 값입니다. */
        [[nodiscard]] static optional<SourceLocation> findSiteOf( const void* pItem );

        ModuleObjectAttachStage getAttachStage() const override { return ModuleObjectAttachStage::BeforeTypes; }

    protected:
        /** @brief 살아 있는 정적 등록자 사슬에 오릅니다. 모듈 이미지를 올리는 중이면 모듈 객체 사슬에도 단다. */
        StaticRegistrarSite( const void* pItem, SourceLocation site );
        ~StaticRegistrarSite();
        /** @brief 모듈 등록이 붙일 등록자인가입니다. 아니면 파생이 만들 때 붙는다. */
        bool isDeferred() const { return _attachTiming == ModuleObjectAttachTiming::Deferred; }
        /** @brief 이 스레드의 "올리는 중" 자리가 됩니다 — 파생이 등록 함수를 부르는 동안이다. */
        void beginRegistration() const;
        /** @brief 올리기가 끝났다 — "올리는 중" 자리를 놓습니다. */
        void endRegistration() const;

    private:
        StaticRegistrarSite( const void* pItem, SourceLocation site, ModuleObjectAttachTiming attachTiming );

    private:
        const void*                  _pItem; ///< 올린 항목의 주소(함수 포인터 항목이면 nullptr — 찾지 않는다)
        SourceLocation               _site;
        mutable StaticRegistrarSite* _pPrevious; ///< 사슬 이웃 — 정적 `const` 등록자도 이웃이 오르내릴 때 고친다
        mutable StaticRegistrarSite* _pNext;
        ModuleObjectAttachTiming     _attachTiming; ///< 만들 때 모듈 이미지를 올리는 중이었는가
    };

    /**
     * @class StaticRegistrar
     * @brief 정적 등록자의 공통 틀입니다. 등록 함수로 올리고, 떼거나 사라질 때(모듈 등록 해제 · 모듈 언로드 · 프로세스 끝) 올렸던 것만 내리기 함수로 내립니다.
     * @details 기능마다 손으로 쓰던 "등록자 구조체 + 생성자에서 올리기 + 소멸자에서 거절되지 않았으면 내리기" 를 한 벌로 둔다 — 거절된 등록을 내리면 같은 이름의
     *          앞 등록을 지우므로 그 규칙을 한곳에서 지킨다. 기능은 `SW_DEFINE_STATIC_REGISTRAR` 한 줄로 등록자 형식을 만들고, 등록 매크로는 `SW_STATIC_REGISTRATION` 을 쓴다.
     *          올리는 때: 모듈 이미지의 등록자는 모듈 등록이 타입보다 먼저 붙이고 타입을 걷은 뒤 뗀다(핫 리로드는 옛 이미지를 뗀 뒤 새 이미지를 붙인다). 그 밖(실행 파일 ·
     *          링크로 함께 오른 이미지 · 실행 중 지역 등록자)은 만들 때 붙는다(`ModuleImageLoadScope`).
     *          함수는 템플릿 인자가 아니라 생성자 인자로 받는다 — 다른 DLL 이 내보낸 함수의 주소는 MSVC 에서 컴파일 때 상수가 아니다.
     *          언리얼의 콘솔 변수 자동 등록 객체(생성자 등록 · 소멸자 해제)와 compiled-in 지연 등록(`FCompiledInDefer`)을 한 형식에 둔 자리다.
     * @tparam TItem 등록 함수가 받는 항목입니다(대개 `const XRegistration*`, 함수 포인터도 된다).
     */
    template <typename TItem>
    class StaticRegistrar : public StaticRegistrarSite
    {
    public:
        using RegisterFunction   = bool ( * )( TItem item );
        using UnregisterFunction = void ( * )( TItem item );

        /** @param site 등록 매크로가 선 자리(`SW_STATIC_REGISTRATION` 이 `SourceLocation::current()` 를 넘긴다) — 겹친 이름을 두 자리와 함께 알린다 */
        StaticRegistrar( TItem item, RegisterFunction pRegister, UnregisterFunction pUnregister, SourceLocation site = {} )
            : StaticRegistrarSite{ toAddress( item ), site }
            , _item{ item }
            , _pRegister{ pRegister }
            , _pUnregister{ pUnregister }
            , _bAttached{ SW_FALSE }
        {
            if ( isDeferred() == false )
                attachNow();
        }

        ~StaticRegistrar() { detachNow(); }

        StaticRegistrar( const StaticRegistrar& )            = delete;
        StaticRegistrar& operator=( const StaticRegistrar& ) = delete;

        void attach( const ISubsystemLocator& /*scope*/ ) override { attachNow(); }
        void detach( const ISubsystemLocator& /*scope*/ ) override { detachNow(); }

    private:
        /** @brief 항목의 주소입니다 — 객체 포인터만(함수 포인터 항목은 찾지 않는다). */
        static const void* toAddress( TItem item )
        {
            if constexpr ( std::is_pointer_v<TItem> && std::is_object_v<std::remove_pointer_t<TItem>> )
                return static_cast<const void*>( item );
            else
                return nullptr;
        }

        void attachNow()
        {
            beginRegistration();
            _bAttached = _pRegister( _item ) ? SW_TRUE : SW_FALSE;
            endRegistration();
        }

        void detachNow()
        {
            if ( _bAttached == SW_FALSE )
                return;
            _bAttached = SW_FALSE;
            _pUnregister( _item );
        }

    private:
        TItem              _item;        ///< 올릴 항목
        RegisterFunction   _pRegister;   ///< 올리기 함수(모듈 등록이 떼고 다시 붙일 때도 부른다)
        UnregisterFunction _pUnregister; ///< 내리기 함수
        mutable uint8      _bAttached;   ///< 올라 있는가 — 거절됐거나 뗐으면 내리지 않는다. 정적 `const` 등록자도 모듈 등록이 붙이고 뗄 때 고친다
    };

    namespace internal
    {
        /** @brief `SW_DEFINE_REGISTRATION_LIST` 의 형식 인자를 목록 형식으로 바꿉니다. 항목 형식이면 기본 정책(`Reject`) 목록, 목록 형식이면 그대로다. */
        template <typename T>
        struct RegistrationListTypeSelector
        {
            using Type = RegistrationList<T>;
        };
        template <typename T, DuplicateNamePolicy kDuplicatePolicy>
        struct RegistrationListTypeSelector<RegistrationList<T, kDuplicatePolicy>>
        {
            using Type = RegistrationList<T, kDuplicatePolicy>;
        };
        template <typename T>
        using RegistrationListTypeOf = typename RegistrationListTypeSelector<T>::Type;
    } // namespace internal
} // namespace sw

/**
 * @brief 정적 등록 목록을 함수 지역 정적으로 돌려주는 함수 @p getName 을 정의합니다(.cpp 에서 — 이미지마다 하나라 헤더에 두지 않는다).
 * @details 함수 정적이라 다른 TU · DLL 의 정적 등록자가 먼저 와도 비어 있는 채로 서고, 등록자보다 늦게 사라진다. 함수 정적 가변 변수는 이 매크로와
 *          `SW_DEFINE_LOCKED_REGISTRATION_LIST` · `SW_DEFINE_REGISTRATION_SLOT` · `SW_DEFINE_REGISTRATION_CHAIN`(할당 없는 침입형 사슬) 으로만 둔다(린트 `code-patterns` 의 mutableStatics) — 나머지 런타임 상태 · 정책 · 신호는 엔진 · 에디터 서브시스템이 든다.
 *          클래스 안에서는 앞에 `static` 을 붙인다(`static SW_DEFINE_REGISTRATION_LIST( getList, ... )`).
 * @param T 항목 형식, 또는 겹침 정책을 고른 목록 형식의 별칭(`using FatalList = RegistrationList<Item, DuplicateNamePolicy::Fatal>;`). 매크로 인자에는 쉼표를 둘 수 없어 별칭으로 받는다.
 *          나머지 인자는 `RegistrationList` 생성자 인자(목록 이름 · 순서 · 이름 필수 · 대소문자 · 해제 함수)입니다.
 */
#define SW_DEFINE_REGISTRATION_LIST( getName, T, ... )                          \
    ::sw::internal::RegistrationListTypeOf<T>& getName()                        \
    {                                                                           \
        static ::sw::internal::RegistrationListTypeOf<T> s_list{ __VA_ARGS__ }; \
        return s_list;                                                          \
    }

/**
 * @brief 자기 잠금을 든 정적 등록 목록(`LockedRegistrationList`)을 함수 지역 정적으로 돌려주는 함수 @p getName 을 정의합니다(.cpp 에서). 나머지 인자는 목록 생성자 인자입니다.
 * @details 모듈 로더 스레드의 등록자와 런타임 조회가 겹치는 표가 쓴다 — 잠금이 없는 표는 `SW_DEFINE_REGISTRATION_LIST`.
 */
#define SW_DEFINE_LOCKED_REGISTRATION_LIST( getName, T, ... )         \
    ::sw::LockedRegistrationList<T>& getName()                        \
    {                                                                 \
        static ::sw::LockedRegistrationList<T> s_list{ __VA_ARGS__ }; \
        return s_list;                                                \
    }

/**
 * @brief 본 목록과 거절 목록을 한 객체에 든 정적 표(`LockedRegistrationListWithRejected`)를 함수 지역 정적으로 돌려주는 함수 @p getName 을 정의합니다(.cpp 에서).
 * @details 나머지 인자는 거절 목록 이름, 그 뒤로 본 목록의 생성자 인자입니다.
 */
#define SW_DEFINE_LOCKED_REGISTRATION_LIST_WITH_REJECTED( getName, T, ... )       \
    ::sw::LockedRegistrationListWithRejected<T>& getName()                        \
    {                                                                             \
        static ::sw::LockedRegistrationListWithRejected<T> s_list{ __VA_ARGS__ }; \
        return s_list;                                                            \
    }

/**
 * @brief 기능의 정적 등록자 형식 @p RegistrarType 을 정의합니다(헤더, `namespace sw` 안). @p TItem 을 받아 @p pRegister 로 올리고 @p pUnregister 로 내린다(`StaticRegistrar`).
 */
#define SW_DEFINE_STATIC_REGISTRAR( RegistrarType, TItem, pRegister, pUnregister )                                                                \
    struct RegistrarType final : ::sw::StaticRegistrar<TItem>                                                                                     \
    {                                                                                                                                             \
        explicit RegistrarType( TItem item, ::sw::SourceLocation site = {} ) : ::sw::StaticRegistrar<TItem>{ item, pRegister, pUnregister, site } \
        {                                                                                                                                         \
        }                                                                                                                                         \
    }

/**
 * @brief 등록 항목 하나와 그 정적 등록자(`StaticRegistrar`)를 .cpp 의 파일 범위에 둡니다. 기능의 등록 매크로가 이것 한 줄로 끝난다.
 * @param tag 정적 이름의 앞머리입니다(기능마다 달라 한 TU 에 여러 기능을 등록해도 이름이 부딪히지 않는다). @param id 등록마다 다른 식별자입니다.
 * @param RegistrationType 항목 형식, @param RegistrarType 그 등록자 형식이고, 나머지 인자는 항목의 중괄호 초기화 값입니다.
 */
#define SW_STATIC_REGISTRATION( tag, RegistrationType, RegistrarType, id, ... ) \
    static const RegistrationType sw_##tag##_##id{ __VA_ARGS__ };               \
    static const RegistrarType    sw_##tag##Registrar_##id                      \
    {                                                                           \
        &sw_##tag##_##id, ::sw::SourceLocation::current()                       \
    }
