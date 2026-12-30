/**
 * @file Subscription.h
 * @brief 등록 하나의 수명을 소유하는 이동 전용 구독(`Subscription`)과, 구독을 만들어 주는 대상(`Subscription::Target`)입니다.
 * @details 등록 API(`MulticastDelegate::add` · `EventDispatcherSubsystem::subscribe` · `NetMessageRouter::registerHandler` …)는 핸들 대신 `Subscription` 을
 *          돌려준다. 구독이 사라지면 등록이 풀리므로 해제를 잊을 수 없다(언리얼 `FDelegateHandle` 은 해제를 호출부가 기억해야 하는 형식이라 쓰지 않는다).
 *          대상이 먼저 사라지면 살아 있는 구독이 모두 무효가 된다 — 그 뒤 구독의 소멸은 아무것도 하지 않는다.
 *          구독은 [[nodiscard]] 다. 반환값을 버리면 그 자리에서 풀리므로, 받지 않는 호출은 컴파일러가 막는다.
 *
 *          대상은 형식 인자로 고른다. 주인의 맨 끝 멤버로 두면 먼저 닫혀, 다른 스레드에서 진행 중인 해제가 끝난 뒤 주인의 다른 멤버가 사라진다.
 *          - `Subscription::Target<uint64>` · `Subscription::Target<TItem>`: 여럿을 받는다. 번호나 항목 주소를 열쇠로 구독을 내고, 풀리면 주인의 해제 함수를 부른다.
 *          - `Subscription::Target<>`: 여럿을 받고 열쇠가 없다. 살아 있는 구독이 있는지만 묻는 멈춤 표와 약한 참조(`WeakRef`)가 쓴다.
 *          - `Subscription::Target<TItem, Subscription::Capacity::Single>`: 하나만 받고 그 항목을 `get` 이 원자 읽기 하나로 돌려준다. 아래 층이 위 층의 관찰자 · 창구를 부르는 자리다.
 *
 *              class UIScreen
 *              {
 *                  void releaseSubscription( uint64 id );
 *                  Subscription::Target<uint64> _subscriptionTarget{ SW_DELEGATE_METHOD( Subscription::Target<uint64>::ReleaseFunction, &UIScreen::releaseSubscription, this ) };
 *              };
 *
 *          구독 목록 · 잠금은 대상 밖 제어 블록(`Subscription::Control`)에 있고 구독이 그 블록을 참조로 살려 둔다 — 구독이 잡는 잠금은 대상이 사라져도 남는다
 *          (언리얼 `TSharedPtr` 의 `FReferenceControllerBase` 가 객체보다 오래 사는 것과 같은 자리).
 *          할당기 · 단언 · 잠금이 이 헤더를 쓰므로 Core 의 가장 아래 층에 서고(`CoreLayers.toml`), 대상은 상수 초기화되어 `main` 전에도 읽힌다.
 * @note 스레드: 목록(만들기 · 옮기기 · 풀기)은 제어 블록의 스핀 잠금이 지킨다 — 서로 다른 스레드가 같은 대상의 구독을 따로 만들고 풀어도 된다(로그 리스너).
 *       등록 내용 자체(해제 함수)는 주인이 자기 잠금으로 지킨다. 대상의 소멸과 다른 스레드의 구독 해제는 겹쳐도 된다 — 대상의 닫기는 이미 시작한 해제가
 *       끝날 때까지 기다리며 그 뒤의 해제는 아무것도 부르지 않는다. 전체 비우기(`detachAll`)는 기다리지 않는다(대상은 산다).
 */
#pragma once
#include "Core/Base/BuildConfig.h"
#include "Core/Base/Constants.h"
#include "Core/Base/Macros.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"

namespace sw
{
    /**
     * @class Subscription
     * @brief 등록 하나를 소유합니다. 소멸 · `reset` · 이동 대입이 등록을 풉니다. 복사할 수 없습니다.
     * @details 대상의 제어 블록을 참조합니다(대상이 먼저 사라지면 `isActive` 가 false 가 되고 푸는 일은 없다). 빈 구독(기본 생성)은 아무것도 소유하지 않습니다.
     *          여러 개를 들 때는 `vector<Subscription>` 에 담습니다.
     */
    class [[nodiscard]] Subscription
    {
    public:
        /** @brief 대상(`Target`)이 구독을 몇 개 받는지입니다. */
        enum class Capacity : uint8
        {
            Single,   ///< 하나만 받는다. 이미 있으면 거절하거나(`bind` · `tryBind`) 갈아 끼운다(`rebind`)
            Multiple, ///< 여럿을 받는다
        };

        /** @brief 구독을 만들어 주는 대상입니다. 파일 머리말 참고. */
        template <typename T = void, Capacity kCapacity = Capacity::Multiple>
        class Target;

        /** @brief 아무것도 소유하지 않는 빈 구독입니다. */
        constexpr Subscription() noexcept = default;
        /** @brief 등록을 풉니다. */
        ~Subscription()
        {
            if ( _pControl != nullptr )
                reset();
        }

        Subscription( const Subscription& )            = delete;
        Subscription& operator=( const Subscription& ) = delete;

        /** @brief 등록을 넘겨받습니다. @p other 는 빈 구독이 됩니다. */
        Subscription( Subscription&& other ) noexcept { takeFrom( other ); }
        /** @brief 지금 등록을 풀고 @p other 의 등록을 넘겨받습니다. */
        Subscription& operator=( Subscription&& other ) noexcept
        {
            if ( this != &other )
            {
                reset();
                takeFrom( other );
            }
            return *this;
        }

        /**
         * @brief 등록을 지금 풉니다. 빈 구독이거나 대상이 이미 무효화했으면 아무것도 하지 않습니다.
         * @details 주인의 해제 함수는 목록 잠금 밖에서 부르고, 그동안 대상의 닫기는 이 호출이 끝나기를 기다린다.
         */
        SW_API void reset() noexcept;

        /** @brief 대상이 살아 있고 등록을 소유하고 있으면 true 입니다. 대상이 등록을 거절했거나(겹치는 처리기) 먼저 사라졌으면 false 입니다. */
        SW_API bool isActive() const noexcept;

    private:
        /** @brief 대상 하나의 구독 목록과 잠금을 든 제어 블록입니다. 정의는 `Subscription.cpp` 에만 있다(포인터로만 든다 — spin_lock 을 헤더 닫힘에서 뺀다). */
        class Control;
        class TargetBase;

        /** @brief @p other 의 블록 참조와 목록 자리를 그대로 넘겨받습니다(목록의 그 칸이 이 객체를 가리키게 고친다). 이 구독은 비어 있어야 합니다. */
        SW_API void takeFrom( Subscription& other ) noexcept;

    private:
        Control* _pControl{ nullptr };                          ///< 참조하는 제어 블록. 이 구독만 쓴다(대상이 남의 구독 칸을 잠금 밖에서 읽고 쓰는 길이 없다)
        uint64   _key{ 0 };                                     ///< 대상이 등록을 찾는 값(번호 · 항목 주소). 무효화되면 0
        uint32   _listIndex{ constant::InvalidIndex::kUint32 }; ///< 블록의 구독 목록에서 제 칸 번호(블록의 잠금 안에서만). 목록에 없으면 무효 값
    };

    /**
     * @class Subscription::TargetBase
     * @brief 대상의 공통 몫입니다 — 제어 블록과, 구독이 풀릴 때 부르는 함수를 듭니다. 쓰는 이름은 `Subscription::Target` 이다.
     * @details 해제 함수는 주인 포인터와 함수 포인터 한 쌍이다. `Delegate` 를 들지 않는 까닭: 이 헤더가 `Delegate` 보다 아래 층이고, 상수 초기화되어야 하고, 64 바이트를
     *          대상마다 더하지 않는다. 파생은 소멸자 첫 줄에서 `close` 를 부른다.
     */
    class Subscription::TargetBase
    {
    public:
        TargetBase( const TargetBase& )            = delete;
        TargetBase& operator=( const TargetBase& ) = delete;

        /**
         * @brief 이 스레드가 대상 하나의 방송(리스너 부르기) 안에 있는 동안 서는 범위입니다. 스택에 둔다(잠금을 든 `MulticastDelegate`).
         * @details 표시는 Core 이미지의 `Subscription.cpp` 에 하나 있다. 헤더 인라인 `thread_local` 이면 DLL 마다 따로 생겨, 엔진에서 방송하는 동안 모듈 쪽 해제가
         *          자기 방송을 못 알아보고 자기를 기다린다.
         */
        class ScopedBroadcast
        {
        public:
            SW_API explicit ScopedBroadcast( const TargetBase& target ) noexcept;
            SW_API ~ScopedBroadcast();
            ScopedBroadcast( const ScopedBroadcast& )            = delete;
            ScopedBroadcast& operator=( const ScopedBroadcast& ) = delete;

        private:
            friend class TargetBase;
            const TargetBase*      _pTarget;
            const ScopedBroadcast* _pOuter;
        };

        /** @brief 이 스레드가 지금 이 대상의 `ScopedBroadcast` 안이면 true 입니다. 방송 안의 해제가 자기 방송을 기다리지 않게 가른다. */
        [[nodiscard]] SW_API bool isInBroadcastOnThisThread() const noexcept;

    protected:
        /** @brief 구독이 풀릴 때 부르는 함수입니다. 첫 인자는 주인, 둘째는 등록 열쇠다. */
        using RawReleaseFunction = void ( * )( void* pOwner, uint64 key );

        constexpr TargetBase( void* pOwner, RawReleaseFunction pfnRelease ) noexcept
            : _pControl{ nullptr }
            , _pOwner{ pOwner }
            , _pfnRelease{ pfnRelease }
        {
        }
        ~TargetBase() = default;

        // ---- 여럿을 받는 대상 ----
        /** @brief 열쇠 @p key 를 든 구독을 만들어 목록에 올립니다. 닫힌 대상에서 부르면 결함입니다. */
        [[nodiscard]] SW_API Subscription makeSubscriptionOf( uint64 key ) noexcept;
        /** @brief @p subscription 이 이 대상이 낸 살아 있는 구독이면 그 열쇠, 아니면 0 입니다. 구독을 푸는 스레드에서 부릅니다(구독의 블록 칸을 잠금 없이 읽는다). */
        [[nodiscard]] SW_API uint64 findKeyOf( const Subscription& subscription ) const noexcept;
        /** @brief 살아 있는 구독이 하나라도 있으면 true 입니다. 원자 읽기뿐이라 아무 스레드에서 불러도 된다. */
        [[nodiscard]] SW_API bool hasActiveSubscriptions() const noexcept;
        /** @brief 열쇠가 @p key 인 살아 있는 구독 하나를 무효화합니다(해제 함수는 부르지 않는다). 없으면 아무것도 하지 않습니다. */
        SW_API void detachKey( uint64 key ) noexcept;
        /** @brief 살아 있는 구독을 모두 무효화합니다(해제 함수는 부르지 않는다). 진행 중인 해제는 기다리지 않습니다. */
        SW_API void detachAllKeys() noexcept;
        /** @brief 이 대상의 구독을 무효화하고 @p other 의 구독을 데려옵니다. 진행 중인 해제는 기다리지 않습니다(옮기는 대상은 한 스레드 형식뿐이다). */
        SW_API void takeControlFrom( TargetBase& other ) noexcept;

        // ---- 하나만 받는 대상 ----
        // 구독마다 제어 블록을 새로 만들고, 대상의 블록 칸을 먼저 채운 쪽이 자리를 얻는다. 블록은 구독이 풀리면 함께 사라진다.
        /** @brief 자리가 비었으면 열쇠 @p key 의 구독으로 채웁니다. 이미 찼거나 닫혔으면 빈 구독입니다. */
        [[nodiscard]] SW_API Subscription tryOccupy( uint64 key ) noexcept;
        /** @brief 앞 구독을 무효화하고 열쇠 @p key 의 구독으로 자리를 채웁니다. */
        [[nodiscard]] SW_API Subscription occupy( uint64 key ) noexcept;
        /** @brief 지금 도는 해제 함수가 제 자리를 비웁니다. 그 사이 다른 구독이 자리를 채웠으면 두지 않고 지나갑니다. 이 뒤로 대상을 만지지 않는다. */
        SW_API void releaseOccupant() noexcept;
        /** @brief 자리를 잠깐 비우고 블록을 내줍니다(`Target::Suspension`). 비어 있었으면 nullptr 입니다. */
        [[nodiscard]] SW_API Control* suspendOccupant() noexcept;
        /** @brief `suspendOccupant` 가 준 블록을 되돌립니다. 그 구독이 그 사이 풀렸으면 블록을 놓고 false 입니다. 자리가 차 있으면 결함입니다. */
        [[nodiscard]] SW_API bool resumeOccupant( Control* pControl ) noexcept;

        /**
         * @brief 대상을 닫습니다 — 구독을 모두 무효화하고, 다른 스레드에서 진행 중인 해제가 끝날 때까지 기다립니다. 파생의 소멸자만 부릅니다.
         * @details 기다림은 끝까지 한다(포기하면 해제가 소멸된 주인을 만진다). 이 스레드가 이 대상의 해제 안에서 닫으면 그 해제는 기다리지 않는다(자기를 기다리게 된다).
         */
        SW_API void close() noexcept;

    private:
        friend class Subscription;

        atomic<Control*>   _pControl;   ///< 제어 블록. 첫 구독 전(하나만 받는 대상은 비었을 때)에는 nullptr, 닫히면 닫힘 표시(`Subscription.cpp`)
        void*              _pOwner;     ///< 해제 함수의 주인
        RawReleaseFunction _pfnRelease; ///< 구독이 풀릴 때 목록 잠금 밖에서 부르는 함수. 없으면 부르지 않는다
    };

    /**
     * @class Subscription::Target
     * @brief 구독 여럿을 내는 대상입니다. 사라지면 낸 구독이 모두 무효가 됩니다. 복사 · 이동하지 않습니다(해제 함수가 주인 주소를 든다).
     * @details 해제 함수는 항목을 역참조하지 않고 주소로만 찾는다(항목이 소멸 중에 구독을 놓는다). 주인은 해제 함수에서 자기 잠금을 잡는다.
     *          항목을 `RegistrationList` 에 두는 주인은 `RegistrationList::subscribe` 가 이 대상을 안에 들고 대신 낸다.
     * @tparam T 등록의 열쇠입니다. `uint64` 면 주인이 매긴 번호, 항목 형식이면 그 항목의 주소(`T*`), `void` 면 열쇠가 없다.
     */
    template <typename T, Subscription::Capacity kCapacity>
    class Subscription::Target final : public Subscription::TargetBase
    {
        static_assert( kCapacity == Subscription::Capacity::Multiple, "the single-subscription target is the partial specialization below" );

    public:
        using Key = std::conditional_t<std::is_same_v<T, void> || std::is_same_v<T, uint64>, uint64, std::add_pointer_t<T>>;

        /** @brief 구독이 풀렸을 때 그 열쇠로 부르는 주인의 멤버 함수입니다. 목록 잠금은 풀려 있다. `SW_DELEGATE_METHOD` 로 붙인다. */
        class ReleaseFunction
        {
        public:
            /** @brief 비어 있습니다. */
            constexpr ReleaseFunction() noexcept = default;

            /** @brief @p pOwner 의 멤버 함수 @p kMethod( Key ) 를 붙입니다. */
            template <auto kMethod, typename TOwner>
            [[nodiscard]] static constexpr ReleaseFunction create( TOwner* pOwner ) noexcept
            {
                ReleaseFunction function;
                function._pOwner     = pOwner;
                function._pfnRelease = []( void* pRawOwner, uint64 rawKey )
                { ( static_cast<TOwner*>( pRawOwner )->*kMethod )( fromRawKey( rawKey ) ); };
                return function;
            }

            [[nodiscard]] constexpr bool isBound() const noexcept { return _pfnRelease != nullptr; }

        private:
            friend class Target;

            void*              _pOwner{ nullptr };
            RawReleaseFunction _pfnRelease{ nullptr };
        };

        /** @brief 열쇠 없는 대상입니다(`T` 가 `void` 일 때만). */
        template <typename U = T, typename = std::enable_if_t<std::is_same_v<U, void>>>
        constexpr Target() noexcept
            : TargetBase{ nullptr, nullptr }
        {
        }
        /** @param onRelease 구독이 풀리면 부르는 주인의 함수입니다. */
        explicit constexpr Target( ReleaseFunction onRelease ) noexcept
            : TargetBase{ onRelease._pOwner, onRelease._pfnRelease }
        {
        }
        /** @brief 진행 중인 해제가 끝나기를 기다린 뒤 사라집니다. 남은 구독은 무효가 됩니다. */
        ~Target() { close(); }

        Target( const Target& )            = delete;
        Target& operator=( const Target& ) = delete;

        /** @brief 등록 @p key 를 소유하는 구독을 만듭니다. */
        [[nodiscard]] Subscription makeSubscription( Key key ) noexcept
        {
            static_assert( std::is_same_v<T, void> == false, "a keyless target makes subscriptions without a key" );
            return makeSubscriptionOf( toRawKey( key ) );
        }
        /** @brief 열쇠 없는 구독을 만듭니다. */
        [[nodiscard]] Subscription makeSubscription() noexcept
        {
            static_assert( std::is_same_v<T, void>, "this target needs the key of the registration" );
            return makeSubscriptionOf( kSharedKey );
        }

        /** @brief @p subscription 이 이 대상이 낸 살아 있는 구독이면 그 열쇠, 아니면 0(nullptr)입니다. 등록에 주인 구독을 받는 쪽이 씁니다. */
        [[nodiscard]] Key findKey( const Subscription& subscription ) const noexcept { return fromRawKey( findKeyOf( subscription ) ); }
        /** @brief 살아 있는 구독이 하나라도 있으면 true 입니다. 아무 스레드에서 읽어도 된다. */
        [[nodiscard]] bool hasSubscription() const noexcept { return hasActiveSubscriptions(); }
        /** @brief 등록 @p key 의 구독 하나를 무효화합니다(해제 함수는 부르지 않는다 — 한 번 쓰고 끝난 등록). 든 쪽은 `isActive` 로 끝난 것을 가려낸다. */
        void detach( Key key ) noexcept { detachKey( toRawKey( key ) ); }
        /** @brief 살아 있는 구독을 모두 무효화합니다(해제 함수는 부르지 않는다 — 주인이 등록을 따로 비운다). */
        void detachAll() noexcept { detachAllKeys(); }
        /** @brief 이 대상의 구독을 무효화하고 @p other 의 구독을 데려옵니다. 데려온 구독은 이 대상의 해제 함수로 풀린다(주인을 옮기는 `MulticastDelegate`). */
        void takeSubscriptionsFrom( Target& other ) noexcept { takeControlFrom( other ); }

    private:
        static constexpr uint64 kSharedKey = 1; ///< 열쇠 없는 구독이 함께 쓰는 값. 0 은 무효인 구독의 값이라 피한다

        static uint64 toRawKey( Key key ) noexcept
        {
            if constexpr ( std::is_pointer_v<Key> )
                return static_cast<uint64>( reinterpret_cast<uintptr_t>( key ) );
            else
                return key;
        }
        static Key fromRawKey( uint64 rawKey ) noexcept
        {
            if constexpr ( std::is_pointer_v<Key> )
                return reinterpret_cast<Key>( static_cast<uintptr_t>( rawKey ) );
            else
                return rawKey;
        }
    };

    /**
     * @brief 하나만 받는 대상입니다. 건 항목을 소유하지 않고(수명은 건 쪽) `get` 이 돌려줍니다.
     * @details 할당기가 프로파일러의 관찰자를 부르는 자리처럼, 위 층을 모르는 코드가 포인터 하나를 읽는다. 손으로 쓴 원자 칸은 덮어쓰기 · 말없는 실패 · 앞 값 반환이
     *          섞여 두 주인이 서로의 등록을 지웠다.
     *          - `bind` 는 빈 자리에만 건다. 이미 걸려 있으면 이중 등록이라 단언으로 알리고 빈 구독이다(덮어쓰지 않는다).
     *          - `tryBind` 는 이미 걸려 있으면 말없이 빈 구독이다. 먼저 건 쪽이 주인인 자리와, 거절을 부르는 쪽이 알리는 자리(`RegistrationUtil::bindOrLogError`)가 쓴다.
     *          - `rebind` 는 앞 항목을 갈아 끼우고 그 구독을 무효로 한다. 뒤에 건 쪽이 주인인 자리(핫 리로드 순서)만 쓴다.
     *          `get` 은 잠금 · 할당 없는 원자 읽기라 할당기 · 잠금 · 크래시 경로에서 불러도 된다. 거는 일은 제어 블록 하나를 할당한다.
     *          언리얼은 `FMallocProfiler` 같은 칸을 손으로 두고 창구는 `IModularFeatures` 의 이름 표로 둔다. 하나만 받는 자리는 이 형식 하나로 충분하다.
     * @tparam T 거는 항목의 형식입니다. 함수 형식이면 함수 포인터를 든다(`void( Policy& )`).
     */
    template <typename T>
    class Subscription::Target<T, Subscription::Capacity::Single> final : public Subscription::TargetBase
    {
    public:
        /**
         * @class Suspension
         * @brief 걸린 항목을 잠깐 떼어 두었다가 소멸할 때 되돌리는 범위입니다 — 테스트가 호스트(엔진)의 등록을 비우고 자기 것을 걸 때만 씁니다.
         * @details 호스트의 구독은 그대로 두고 자리만 비운다. 소멸 때 자리가 비어 있어야 한다 — 그 사이 건 등록을 먼저 풀지 않았으면 단언한다.
         */
        class [[nodiscard]] Suspension final
        {
        public:
            explicit Suspension( Target& target ) noexcept
                : _target{ target }
                , _pItem{ target._pItem.exchange( nullptr, std::memory_order_acq_rel ) }
                , _pControl{ target.suspendOccupant() }
            {
            }
            ~Suspension()
            {
                if ( _pControl != nullptr && _target.resumeOccupant( _pControl ) )
                    _target._pItem.store( _pItem, std::memory_order_release );
            }

            Suspension( const Suspension& )            = delete;
            Suspension& operator=( const Suspension& ) = delete;

        private:
            Target&  _target;
            T*       _pItem;
            Control* _pControl;
        };

        /** @param pName 거절 · 빈 창구 보고에 나오는 이름입니다. 문자열 리터럴이어야 합니다. */
        explicit constexpr Target( const utf8* pName = "" ) noexcept
            : TargetBase{ this, &Target::releaseItem }
            , _pItem{ nullptr }
            , _pName{ pName }
        {
        }
        /** @brief 남은 구독을 무효로 하고 항목을 비웁니다. 정적 대상은 소멸 뒤에도 읽힌다(프로세스 끝의 해제가 할당 관찰자를 본다) — 그때 `get` 은 nullptr 이다. */
        ~Target()
        {
            close();
            _pItem.store( nullptr, std::memory_order_release );
        }

        Target( const Target& )            = delete;
        Target& operator=( const Target& ) = delete;

        /** @brief 빈 자리에 @p pItem 을 겁니다. 이미 걸려 있으면 이중 등록 결함이라 단언으로 알리고 빈 구독입니다. nullptr 이면 빈 구독입니다. */
        [[nodiscard]] Subscription bind( T* pItem ) noexcept
        {
            Subscription subscription = tryBind( pItem );
            SW_LOW_LEVEL_ASSERT( pItem == nullptr || subscription.isActive(), "Subscription::Target is already bound - release the earlier subscription before binding another item" );
            return subscription;
        }

        /** @brief 빈 자리면 @p pItem 을 겁니다. 이미 걸려 있으면 말없이 빈 구독입니다(부르는 쪽이 `isActive` 를 본다). */
        [[nodiscard]] Subscription tryBind( T* pItem ) noexcept
        {
            if ( pItem == nullptr )
                return {};
            Subscription subscription = tryOccupy( toRawKey( pItem ) );
            if ( subscription.isActive() )
                _pItem.store( pItem, std::memory_order_release );
            return subscription;
        }

        /** @brief 앞 항목이 있어도 @p pItem 으로 갈아 끼웁니다. 앞 구독은 무효가 됩니다. nullptr 이면 빈 구독입니다. */
        [[nodiscard]] Subscription rebind( T* pItem ) noexcept
        {
            if ( pItem == nullptr )
                return {};
            Subscription subscription = occupy( toRawKey( pItem ) );
            _pItem.store( pItem, std::memory_order_release );
            return subscription;
        }

        /** @brief 지금 걸린 항목입니다. 없으면 nullptr 입니다. 어느 스레드에서나 읽습니다. */
        [[nodiscard]] T* get() const noexcept { return _pItem.load( std::memory_order_acquire ); }
        /** @brief 만들 때 받은 이름입니다. */
        [[nodiscard]] const utf8* getName() const noexcept { return _pName; }

    private:
        static uint64 toRawKey( T* pItem ) noexcept { return static_cast<uint64>( reinterpret_cast<uintptr_t>( pItem ) ); }

        /** @brief 구독이 풀렸습니다. 아직 그 항목이면 비우고 자리를 내줍니다. */
        static void releaseItem( void* pOwner, uint64 rawKey )
        {
            Target& target    = *static_cast<Target*>( pOwner );
            T*      pExpected = reinterpret_cast<T*>( static_cast<uintptr_t>( rawKey ) );
            (void)target._pItem.compare_exchange_strong( pExpected, nullptr, std::memory_order_acq_rel, std::memory_order_relaxed );
            target.releaseOccupant();
        }

    private:
        atomic<T*>  _pItem; ///< 걸린 항목
        const utf8* _pName; ///< 만들 때 받은 이름
    };

    /** @brief 배포에 없는 개발 대상(`Subscription::Target<build::PresentInDev<T>, Subscription::Capacity::Single>`)입니다. 이름만 들고(빈 창구 보고) `get` 은 컴파일 때 nullptr 이다(`build::AbsentInShipping`). */
    template <typename T>
    class Subscription::Target<build::AbsentInShipping<T>, Subscription::Capacity::Single> final
    {
    public:
        class [[nodiscard]] Suspension final
        {
        public:
            explicit Suspension( Target& ) noexcept {}
        };

        explicit constexpr Target( const utf8* pName = "" ) noexcept
            : _pName{ pName }
        {
        }

        [[nodiscard]] Subscription        bind( T* ) noexcept { return {}; }
        [[nodiscard]] Subscription        tryBind( T* ) noexcept { return {}; }
        [[nodiscard]] Subscription        rebind( T* ) noexcept { return {}; }
        [[nodiscard]] static constexpr T* get() noexcept { return nullptr; }
        [[nodiscard]] const utf8*         getName() const noexcept { return _pName; }

    private:
        const utf8* _pName; ///< 만들 때 받은 이름
    };
} // namespace sw

/**
 * @brief `SW_DEFINE_SUBSCRIPTION_TARGET` 이 정의하는 함수의 선언(세미콜론 앞까지)입니다. 선언이 따로 필요한 쪽(클래스 멤버 · 다른 TU)만 쓴다.
 * @details 대상은 정적 초기화(등록자 생성자)에서 불려 던지면 잡을 곳이 없으므로 `noexcept` 가 계약이다. 정의 매크로가 같은 매크로를 지나므로 선언과 정의가 어긋날 수 없다.
 */
#define SW_DECLARE_SUBSCRIPTION_TARGET( getName, T ) ::sw::Subscription::Target<T, ::sw::Subscription::Capacity::Single>& getName() noexcept

/**
 * @brief 하나만 받는 대상을 함수 지역 정적으로 돌려주는 함수 @p getName 을 정의합니다(.cpp 에서). 다른 이미지가 정적 등록자로 거는 창구가 쓴다(`RegistrationUtil::bindOrLogError`).
 * @details 함수 정적 가변 변수는 이 매크로와 `SW_DEFINE_REGISTRATION_LIST` 류로만 둔다(린트 `code-patterns`). 나머지 런타임 상태는 엔진 · 에디터 서브시스템이 든다.
 * @param T 거는 항목의 형식입니다. @param pTargetName 거절 · 빈 창구 보고에 나오는 이름(문자열 리터럴)입니다.
 */
#define SW_DEFINE_SUBSCRIPTION_TARGET( getName, T, pTargetName )                                            \
    SW_DECLARE_SUBSCRIPTION_TARGET( getName, T )                                                            \
    {                                                                                                       \
        static ::sw::Subscription::Target<T, ::sw::Subscription::Capacity::Single> s_target{ pTargetName }; \
        return s_target;                                                                                    \
    }
