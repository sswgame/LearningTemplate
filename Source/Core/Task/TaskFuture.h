/**
 * @file TaskFuture.h
 * @brief C++17 에서 쓰는 체이닝 가능한 비동기 TaskFuture<T> · TaskPromise<T> 입니다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/StdHeaders.h"
#include "Core/Base/atomic.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Memory/Memory.h"

#include <condition_variable>

namespace sw
{
    template <typename T>
    class TaskFuture;
    template <typename T>
    class TaskPromise;

    namespace internal
    {
        /**
         * @struct FutureContinuation
         * @brief 완료 뒤에 부를 후속 하나입니다. 후속 상태(다음 future 의 상태 + 사용자 함수)를 원본이 쥐고, 부르기는 그 상태의 멤버 함수 바인딩이다.
         * @details 결과 future 를 버려도 후속은 돌아야 해서 원본이 강하게 쥔다. 사용자 함수를 람다 캡처로 델리게이트에 담지 않으므로 크기 상한에 닿지 않는다.
         */
        template <typename TSignature>
        struct FutureContinuation
        {
            shared_ptr<void>     _pOwner;  ///< `_call` · `_abandon` 이 가리키는 후속 상태
            Delegate<TSignature> _call;    ///< `_pOwner` 의 멤버 함수(원본이 값을 받았을 때)
            Delegate<void()>     _abandon; ///< `_pOwner` 의 `abandon`(원본이 값 없이 끝났을 때 — 후속의 future 도 같은 식으로 끝낸다)
        };

        /**
         * @struct SharedFutureSignal
         * @brief future 의 완료 신호입니다. 값 타입과 상관없는 부분을 모두 담습니다.
         *
         * @details `SharedFutureState<T>` 와 `SharedFutureState<void>` 가 함께 씁니다: 뮤텍스 · 조건 변수 · `_bReady` · `wait` · `waitFor`,
         *          그리고 "락 안에서 표시하고, 알림과 후속 작업(continuation) 호출은 락 밖에서" 라는 순서 규칙입니다. 그 규칙은
         *          틀리기 쉽습니다. 후속 작업이 다시 이 future 를 건드릴 수 있어 락 밖에서 불러야 하고, 이동시킨 델리게이트를 다시
         *          읽어서도 안 됩니다(use-after-move).
         *
         *          그래서 여기 한 벌만 둡니다. 값을 어디에 어떻게 저장할지는 특수화가 람다로 넘깁니다.
         *
         *          끝은 둘이다: 값을 받았거나(`_bReady`), 마지막 약속 핸들이 값을 넣지 않고 사라졌거나(`_bAbandoned`, std 의 broken_promise).
         *          버려진 future 는 `wait` 가 돌아오고 `waitFor` 는 false 이며 `isReady` 는 false 로 남는다. 버려진 것을 `get` 하면 줄 값이 없어 멈춘다.
         */
        struct SharedFutureSignal
        {
            mutable mutex                       _mutex;
            mutable std::condition_variable_any _cv;
            atomic<bool>                        _bReady;
            atomic<bool>                        _bAbandoned;   ///< 값을 받지 못한 채 끝났다. `_bReady` 와 함께 서지 않는다
            atomic<uint32>                      _promiseCount; ///< 이 상태를 가리키는 약속 핸들 수(`PromiseStateRef`). `then` 이 만든 상태는 0 이다

            SharedFutureSignal()
                : _mutex{}
                , _cv{}
                , _bReady{ SW_FALSE }
                , _bAbandoned{ SW_FALSE }
                , _promiseCount{ 0 }
            {
            }

            /** @brief 값을 받았거나 버려져서 더 기다릴 것이 없는지입니다. */
            bool isFinished() const { return _bReady.load( std::memory_order_acquire ) || _bAbandoned.load( std::memory_order_acquire ); }

            /** @brief 끝날 때까지 기다립니다(값을 받았거나 버려졌다). */
            void wait() const
            {
                if ( isFinished() )
                    return;

                UniqueLock<mutex> lock{ _mutex };
                _cv.wait( lock, [this]() SW_REQUIRES_LOCK( _mutex )
                {
                    return isFinished();
                } );
            }

            /** @brief @p timeout 까지 기다립니다. 값을 받았으면 true 입니다(버려졌으면 바로 false). 0 이면 기다리지 않고 지금 상태만 봅니다. 끝없는 대기는 `wait`. */
            bool waitFor( Duration timeout ) const
            {
                if ( isFinished() )
                    return _bReady.load( std::memory_order_acquire );

                // `AsyncReadHandle::waitFor` 와 같은 상한(uint32 밀리초) — 시계에 더할 때 넘치지 않게 자른다
                constexpr Duration kMaxWait = Duration::fromMilliseconds( std::numeric_limits<uint32>::max() );
                const Duration     clamped  = timeout < kMaxWait ? timeout : kMaxWait;
                UniqueLock<mutex>  lock{ _mutex };
                (void)_cv.wait_for( lock, clamped.toChrono(), [this]() SW_REQUIRES_LOCK( _mutex )
                {
                    return isFinished();
                } );
                return _bReady.load( std::memory_order_acquire );
            }

            /**
             * @brief 값 없이 끝난 것으로 표시하고 기다리는 쪽을 깨운 뒤, 보관해 둔 후속을 부르지 않고 그 future 들도 같은 식으로 끝냅니다. 이미 끝났으면 아무것도 하지 않습니다.
             * @param listStorage 보관 중인 후속 목록
             * @details 후속의 `_abandon` 은 락 밖에서 부른다(`markReadyAndTakeContinuationList` 와 같은 순서 규칙).
             */
            template <typename TList>
            void abandonWithContinuationList( TList& listStorage )
            {
                if ( isFinished() )
                    return; // 값을 넣은 약속의 마지막 핸들이 사라질 때마다 온다 - 잠그지 않는다
                TList listContinuation;
                bool  bMarkedNow = false;
                {
                    ScopedLock<mutex> lock{ _mutex };
                    if ( isFinished() == false )
                    {
                        _bAbandoned.store( true, std::memory_order_release );
                        listContinuation = std::move( listStorage );
                        bMarkedNow       = true;
                    }
                }
                if ( bMarkedNow == false )
                    return;
                _cv.notify_all();
                for ( const auto& continuation : listContinuation )
                {
                    continuation._abandon();
                }
            }

            /**
             * @brief 완료로 표시하고 보관해 둔 후속 목록을 반환합니다. 이미 끝났으면 빈 목록을 반환합니다.
             * @param listStorage 보관 중인 후속 목록
             * @param storeValue  값을 저장하는 일. 락 안에서 부릅니다(타입마다 하는 일이 다릅니다).
             * @details 반환받은 후속은 호출하는 쪽이 락 밖에서 건 차례대로 부릅니다. 락 안에서 부르면 그 콜백이 다시 이 future 를
             *          건드릴 때 교착합니다. 알림은 값이 보이게 된 뒤에 한 번만 보냅니다.
             */
            template <typename TList, typename FStoreValue>
            TList markReadyAndTakeContinuationList( TList& listStorage, FStoreValue&& storeValue )
            {
                // 반환은 이 변수 하나로만 한다. 분기마다 다른 객체를 반환하면 NRVO 가 막힌다(-Wnrvo).
                TList listContinuation;
                bool  bMarkedNow = false;
                {
                    ScopedLock<mutex> lock{ _mutex };
                    if ( isFinished() == false ) // 버려진 뒤의 값은 받을 쪽이 없다(약속 핸들이 남아 있지 않아 닿지 않는 길이다)
                    {
                        storeValue();
                        _bReady.store( true, std::memory_order_release );
                        listContinuation = std::move( listStorage );
                        bMarkedNow       = true;
                    }
                }
                if ( bMarkedNow )
                    _cv.notify_all();
                return listContinuation;
            }

            /**
             * @brief 후속을 보관하거나, 이미 끝났으면 그대로 반환합니다(보관했으면 빈 후속).
             * @details 반환받았으면 호출하는 쪽이 락 밖에서 부릅니다 — 값을 받았으면 `_call`, 버려졌으면 `_abandon` 입니다. 갈 곳을 하나만 정하므로 이동시킨 값을 다시 읽는 곳이 없습니다.
             *          후속은 목록에 건 차례대로 쌓습니다. 한 future 에 `then` 을 두 번 걸거나 `whenAll` · `whenAny` 가 쓰는
             *          future 에 사용자가 `then` 을 걸 수 있어서, 덮어쓰면 먼저 건 쪽의 결과 future 가 영영 끝나지 않습니다.
             */
            template <typename TContinuation>
            TContinuation takeImmediateOrStore( TContinuation continuation, vector<TContinuation>& outListStorage )
            {
                ScopedLock<mutex> lock{ _mutex };
                if ( isFinished() )
                    return continuation;
                outListStorage.push_back( std::move( continuation ) );
                return TContinuation{};
            }
        };
    } // namespace internal

    namespace internal
    {
        template <typename T>
        struct SharedFutureState : SharedFutureSignal
        {
            using Continuation = FutureContinuation<void( const T& )>;

            std::aligned_storage_t<sizeof( T ), alignof( T )> _storage;
            vector<Continuation>                              _listContinuation;

            SharedFutureState()
                : SharedFutureSignal{}
                , _storage{}
                , _listContinuation{}
            {
            }

            /** @brief 완료됐으면(`_bReady`) 값이 `_storage` 에 있으므로 파괴합니다. */
            ~SharedFutureState()
            {
                if ( _bReady.load( std::memory_order_acquire ) )
                    reinterpret_cast<T*>( &_storage )->~T();
            }

            /** @brief 값을 복사해 넣고 완료로 표시합니다. */
            void setValue( const T& value )
            {
                callContinuationList( markReadyAndTakeContinuationList( _listContinuation, [&]()
                { sw_placement_new( &_storage ) T( value ); } ) );
            }

            /** @brief 값을 옮겨 넣고 완료로 표시합니다. */
            void setValue( T&& value )
            {
                callContinuationList( markReadyAndTakeContinuationList( _listContinuation, [&]()
                { sw_placement_new( &_storage ) T( std::move( value ) ); } ) );
            }

            /** @brief 넘겨받은 후속을 건 차례대로 부릅니다(락 밖). */
            void callContinuationList( const vector<Continuation>& listContinuation ) const
            {
                for ( const Continuation& continuation : listContinuation )
                {
                    continuation._call( *reinterpret_cast<const T*>( &_storage ) );
                }
            }

            /** @brief 완료를 기다린 뒤 값을 반환합니다. 약속이 값 없이 사라진 future 는 줄 값이 없어 멈춥니다(`wait` 뒤 `isReady` 로 가른다). */
            const T& get() const
            {
                wait();
                if ( _bReady.load( std::memory_order_acquire ) == false )
                    SW_LOW_LEVEL_FATAL( "TaskFuture::get: 약속이 값을 넣지 않고 사라진 future 다 - wait() 뒤에 isReady() 로 가른다" );
                return *reinterpret_cast<const T*>( &_storage );
            }

            /** @brief 완료 뒤에 부를 후속을 겁니다. 이미 값을 받았으면 바로 부르고, 버려졌으면 후속의 future 도 버려진 것으로 끝냅니다. */
            void setContinuation( Continuation continuation )
            {
                const Continuation immediate = takeImmediateOrStore( std::move( continuation ), _listContinuation );
                if ( immediate._call.isBound() == false )
                    return;
                if ( _bReady.load( std::memory_order_acquire ) )
                    immediate._call( *reinterpret_cast<const T*>( &_storage ) );
                else
                    immediate._abandon();
            }

            /** @brief 값을 받지 못한 채 끝냅니다(`SharedFutureSignal::abandonWithContinuationList`). 마지막 약속 핸들의 소멸과 버려진 원본의 후속이 부릅니다. */
            void abandon() { abandonWithContinuationList( _listContinuation ); }
        };

        template <>
        struct SharedFutureState<void> : SharedFutureSignal
        {
            using Continuation = FutureContinuation<void()>;

            vector<Continuation> _listContinuation;

            SharedFutureState()
                : SharedFutureSignal{}
                , _listContinuation{}
            {
            }

            /** @brief 완료로 표시합니다 (보관할 값이 없습니다). */
            void setValue()
            {
                const vector<Continuation> listContinuation = markReadyAndTakeContinuationList( _listContinuation, []() {} );
                for ( const Continuation& continuation : listContinuation )
                {
                    continuation._call();
                }
            }

            /** @brief 완료를 기다립니다(반환할 값이 없습니다). 약속이 완료를 알리지 않고 사라진 future 는 값 있는 쪽과 같이 멈춥니다. */
            void get() const
            {
                wait();
                if ( _bReady.load( std::memory_order_acquire ) == false )
                    SW_LOW_LEVEL_FATAL( "TaskFuture::get: 약속이 끝내지 않고 사라진 future 다 - wait() 뒤에 isReady() 로 가른다" );
            }

            /** @brief 완료 뒤에 부를 후속을 겁니다. 이미 완료됐으면 바로 부르고, 버려졌으면 후속의 future 도 버려진 것으로 끝냅니다. */
            void setContinuation( Continuation continuation )
            {
                const Continuation immediate = takeImmediateOrStore( std::move( continuation ), _listContinuation );
                if ( immediate._call.isBound() == false )
                    return;
                if ( _bReady.load( std::memory_order_acquire ) )
                    immediate._call();
                else
                    immediate._abandon();
            }

            /** @brief 완료를 알리지 못한 채 끝냅니다(값 있는 쪽의 `abandon` 과 같다). */
            void abandon() { abandonWithContinuationList( _listContinuation ); }
        };

        /**
         * @class PromiseStateRef
         * @brief 약속 핸들이 쥐는 공유 상태 참조입니다. 마지막 약속 핸들이 값을 넣지 않고 사라지면 그 상태를 버려진 것으로 끝냅니다.
         * @details `TaskPromise` 는 복사해도 같은 약속이라(공유 상태의 핸들) 핸들 수를 상태에 센다. 값을 넣지 않은 채 마지막 핸들이 사라지면 그 future 를
         *          기다리는 쪽이 영영 깨어나지 못했다. 언리얼 `TPromise` 는 이것을 소멸자 단언으로만 막고(이동 전용), std 는 broken_promise 로 끝낸다 — 여기는 뒤쪽이다.
         */
        template <typename T>
        class PromiseStateRef
        {
        public:
            PromiseStateRef()
                : _pState{ sw::make_shared<SharedFutureState<T>>() }
            {
                retain();
            }
            PromiseStateRef( const PromiseStateRef& other )
                : _pState{ other._pState }
            {
                retain();
            }
            PromiseStateRef( PromiseStateRef&& other ) noexcept
                : _pState{ std::move( other._pState ) }
            {
                other._pState.reset(); // 옮긴 쪽은 핸들이 아니다(수를 그대로 넘겨받았다)
            }
            PromiseStateRef& operator=( const PromiseStateRef& other )
            {
                if ( this != &other )
                {
                    release();
                    _pState = other._pState;
                    retain();
                }
                return *this;
            }
            PromiseStateRef& operator=( PromiseStateRef&& other ) noexcept
            {
                if ( this != &other )
                {
                    release();
                    _pState = std::move( other._pState );
                    other._pState.reset();
                }
                return *this;
            }
            ~PromiseStateRef() { release(); }

            /** @brief 공유 상태입니다. 옮겨 간 핸들은 nullptr 입니다. */
            const sw::shared_ptr<SharedFutureState<T>>& get() const { return _pState; }

        private:
            void retain()
            {
                if ( _pState != nullptr )
                    _pState->_promiseCount.fetch_add( 1, std::memory_order_relaxed );
            }

            /** @brief 이 핸들을 놓습니다. 마지막 핸들이면 상태를 버려진 것으로 끝냅니다(이미 값을 받았으면 아무 일도 없다). */
            void release()
            {
                if ( _pState == nullptr )
                    return;
                if ( _pState->_promiseCount.fetch_sub( 1, std::memory_order_acq_rel ) == 1 )
                    _pState->abandon();
                _pState.reset();
            }

        private:
            sw::shared_ptr<SharedFutureState<T>> _pState;
        };

        /**
         * @struct FutureThenState
         * @brief `then` 이 만드는 다음 future 의 상태와 사용자 함수입니다. 원본 future 가 `FutureContinuation` 으로 쥐고 `run` 을 부른다.
         * @tparam TResult   사용자 함수의 결과(다음 future 의 값)
         * @tparam F         사용자 함수(값으로 든다)
         * @tparam TSource   원본 future 의 값(void 원본은 비운다)
         */
        template <typename TResult, typename F, typename... TSource>
        struct FutureThenState : SharedFutureState<TResult>
        {
            F _function;

            explicit FutureThenState( F function )
                : SharedFutureState<TResult>{}
                , _function{ std::move( function ) }
            {
            }

            /** @brief 원본 값으로 사용자 함수를 부르고 결과로 이 future 를 끝냅니다. */
            void run( const TSource&... source )
            {
                if constexpr ( std::is_void_v<TResult> )
                {
                    _function( source... );
                    this->setValue();
                }
                else
                {
                    this->setValue( _function( source... ) );
                }
            }
        };
    } // namespace internal

    /**
     * @class TaskFuture
     * @brief C++17 기반의 비동기 결과 수신과 후속 작업(.then) 체이닝을 맡는 래퍼입니다.
     */
    template <typename T>
    class TaskFuture
    {
    public:
        TaskFuture()
            : _pState{ nullptr }
        {
        }

        explicit TaskFuture( sw::shared_ptr<internal::SharedFutureState<T>> pState )
            : _pState{ std::move( pState ) }
        {
        }

        bool isValid() const { return _pState != nullptr; }
        bool isReady() const { return _pState != nullptr && _pState->_bReady.load( std::memory_order_acquire ); }

        /**
         * @brief 여러 TaskFuture 가 모두 완료되면 결과를 벡터로 모아 주는 future 를 반환합니다(Promise.all / WhenAll).
         * @details 결과 벡터는 입력과 길이가 같고 순서도 그대로입니다. 유효하지 않은 future 슬롯은 기본값으로 남습니다. 그런
         *          future 는 `then` 이 콜백을 등록해 주지 않으므로 기다릴 수 없기 때문입니다. 목록이 비었거나 모두 유효하지 않으면
         *          이미 완료된 future 를 반환합니다.
         *          템플릿인 까닭: std 구성의 `vector` 는 별칭이라 `vector<bool>` 이라고 적기만 해도 원소 검사가 걸린다. 부를 때까지 미뤄 `TaskFuture<bool>` 이 된다.
         */
        template <typename U = T>
        [[nodiscard]] static TaskFuture<vector<U>> whenAll( const vector<TaskFuture<U>>& listFuture );

        /**
         * @brief 여러 TaskFuture 중 가장 먼저 완료된 것의 결과를 받는 future 를 반환합니다(Promise.race / WhenAny).
         * @details 유효하지 않은 future 는 후보에서 뺍니다. 후보가 하나도 없으면 유효하지 않은 future(`isValid() == false`)를
         *          반환합니다. 값을 만들 방법이 없으므로 기다리게 두면 안 되기 때문입니다.
         */
        [[nodiscard]] static TaskFuture<T> whenAny( const vector<TaskFuture<T>>& listFuture );

        const T& get() const
        {
            return ::sw::internal::LowLevelReportUtil::requireNonNull( _pState.get(), SW_FUNCTION_SIGNATURE ).get();
        }

        void wait() const
        {
            if ( _pState != nullptr )
                _pState->wait();
        }

        /** @brief @p timeout 까지 기다립니다. 값을 받았으면 true, 무효하거나 약속이 버려진 future 는 바로 false 입니다. 0 이면 기다리지 않습니다. */
        bool waitFor( Duration timeout ) const
        {
            return _pState != nullptr && _pState->waitFor( timeout );
        }

        template <typename F>
        auto then( F&& continuationFunc ) const -> TaskFuture<std::invoke_result_t<F, const T&>>
        {
            using ReturnType = std::invoke_result_t<F, const T&>;

            // 원본이 무효하면 결과도 무효다. 유효한(그러나 아무도 값을 넣어 주지 않는) future 를 반환하면 그것을 `wait()` 할 때
            // 영원히 멈춘다. 호출부마다 우회하게 두지 않고 근본 원인을 여기서 막는다. 무효한 future 는 `wait()` 가 바로 돌아오고,
            // `waitFor` 는 false 이며, `isValid()` 로 확인할 수 있다. "무효가 들어오면 무효가 나간다" 가 체인 전체에 전해진다.
            if ( _pState == nullptr )
                return TaskFuture<ReturnType>{};

            using ThenState                 = internal::FutureThenState<ReturnType, std::decay_t<F>, T>;
            sw::shared_ptr<ThenState> pThen = sw::make_shared<ThenState>( std::forward<F>( continuationFunc ) );
            _pState->setContinuation( { pThen, SW_DELEGATE_METHOD( Delegate<void( const T& )>, &ThenState::run, pThen.get() ), SW_DELEGATE_METHOD( Delegate<void()>, &ThenState::abandon, pThen.get() ) } );
            return TaskFuture<ReturnType>( std::move( pThen ) );
        }

    private:
        sw::shared_ptr<internal::SharedFutureState<T>> _pState;
    };

    template <>
    class TaskFuture<void>
    {
    public:
        TaskFuture()
            : _pState{ nullptr }
        {
        }

        explicit TaskFuture( sw::shared_ptr<internal::SharedFutureState<void>> pState )
            : _pState{ std::move( pState ) }
        {
        }

        bool isValid() const { return _pState != nullptr; }
        bool isReady() const { return _pState != nullptr && _pState->_bReady.load( std::memory_order_acquire ); }

        void get() const
        {
            ::sw::internal::LowLevelReportUtil::requireNonNull( _pState.get(), SW_FUNCTION_SIGNATURE ).get();
        }

        void wait() const
        {
            if ( _pState != nullptr )
                _pState->wait();
        }

        /** @brief @p timeout 까지 기다립니다. 값을 받았으면 true, 무효하거나 약속이 버려진 future 는 바로 false 입니다. 0 이면 기다리지 않습니다. */
        bool waitFor( Duration timeout ) const
        {
            return _pState != nullptr && _pState->waitFor( timeout );
        }

        template <typename F>
        auto then( F&& continuationFunc ) const -> TaskFuture<std::invoke_result_t<F>>
        {
            using ReturnType = std::invoke_result_t<F>;

            // 원본이 무효하면 결과도 무효다(값 있는 `then` 과 같은 규칙 — 유효하지만 아무도 채우지 않는 future 는 `wait()` 가
            // 영원히 멈춘다).
            if ( _pState == nullptr )
                return TaskFuture<ReturnType>{};

            using ThenState                 = internal::FutureThenState<ReturnType, std::decay_t<F>>;
            sw::shared_ptr<ThenState> pThen = sw::make_shared<ThenState>( std::forward<F>( continuationFunc ) );
            _pState->setContinuation( { pThen, SW_DELEGATE_METHOD( Delegate<void()>, &ThenState::run, pThen.get() ), SW_DELEGATE_METHOD( Delegate<void()>, &ThenState::abandon, pThen.get() ) } );
            return TaskFuture<ReturnType>( std::move( pThen ) );
        }

    private:
        sw::shared_ptr<internal::SharedFutureState<void>> _pState;
    };

    /**
     * @class TaskPromise
     * @brief 비동기 연산의 생산자 쪽에서 값을 설정하는 프라미스입니다.
     * @details 복사해도 같은 약속입니다(공유 상태의 핸들). 값을 넣지 않은 채 마지막 핸들이 사라지면 그 future 는 버려진 것으로 끝납니다 —
     *          기다리던 쪽이 깨어나고 `isReady` 는 false 로 남습니다(`internal::PromiseStateRef`).
     */
    template <typename T>
    class TaskPromise
    {
    public:
        TaskPromise()
            : _state{}
        {
        }

        TaskFuture<T> getFuture() const
        {
            return TaskFuture<T>( _state.get() );
        }

        void setValue( const T& value )
        {
            if ( _state.get() != nullptr )
                _state.get()->setValue( value );
        }

        void setValue( T&& value )
        {
            if ( _state.get() != nullptr )
                _state.get()->setValue( std::move( value ) );
        }

    private:
        internal::PromiseStateRef<T> _state;
    };

    template <>
    class TaskPromise<void>
    {
    public:
        TaskPromise()
            : _state{}
        {
        }

        TaskFuture<void> getFuture() const
        {
            return TaskFuture<void>( _state.get() );
        }

        void setValue()
        {
            if ( _state.get() != nullptr )
                _state.get()->setValue();
        }

    private:
        internal::PromiseStateRef<void> _state;
    };

    // 정적 함수 몸통은 TaskPromise 가 완전해진 뒤에 둔다.
    template <typename T>
    template <typename U>
    TaskFuture<vector<U>> TaskFuture<T>::whenAll( const vector<TaskFuture<U>>& listFuture )
    {
        static_assert( std::is_same_v<U, T>, "whenAll takes futures of this TaskFuture's value type" );
        // 유효하지 않은 future 는 세지 않는다. `then` 은 상태가 없으면 콜백을 걸지 않고 그냥 돌아간다. 그런 것을
        // 카운트다운에 넣으면 0 에 닿지 못해 결과 future 가 영원히 끝나지 않는다. 기본 생성된 future 하나가 섞이는 것만으로
        // 대기가 멈춘다.
        size_t validCount = 0;
        for ( const TaskFuture<T>& future : listFuture )
        {
            if ( future.isValid() )
                ++validCount;
        }

        // 빈 목록도, 모두 유효하지 않은 목록도 여기로 온다. 슬롯은 남기고 기본값으로 채운다.
        if ( validCount == 0 )
        {
            TaskPromise<vector<T>> promise;
            promise.setValue( vector<T>( listFuture.size() ) );
            return promise.getFuture();
        }

        struct WhenAllContext
        {
            mutex                  _mutex{};
            TaskPromise<vector<T>> _promise{};
            vector<T>              _listResult{};
            size_t                 _remaining{ 0 };
        };

        sw::shared_ptr<WhenAllContext> pContext = sw::make_shared<WhenAllContext>();
        pContext->_listResult.resize( listFuture.size() );
        pContext->_remaining = validCount;

        for ( size_t futureIndex = 0; futureIndex < listFuture.size(); ++futureIndex )
        {
            if ( listFuture[futureIndex].isValid() == false )
                continue;

            listFuture[futureIndex].then( [pContext, futureIndex]( const T& result )
            {
                bool bDone = false;
                {
                    ScopedLock<mutex> lock{ pContext->_mutex };
                    pContext->_listResult[futureIndex] = result;
                    --pContext->_remaining;
                    if ( pContext->_remaining == 0 )
                        bDone = true;
                }
                if ( bDone )
                    pContext->_promise.setValue( std::move( pContext->_listResult ) ); // 마지막 결과다 — 남은 쓰는 쪽이 없어 복사하지 않고 넘긴다
            } );
        }

        return pContext->_promise.getFuture();
    }

    template <typename T>
    TaskFuture<T> TaskFuture<T>::whenAny( const vector<TaskFuture<T>>& listFuture )
    {
        // 이길 후보가 하나도 없으면 값을 만들 방법이 없다. 유효한 future 를 반환하면 아무도 값을 넣어 주지 않아 `wait()` 가
        // 영원히 멈춘다. `isValid()` 가 false 인 future 를 반환하면 `wait()` 는 바로 돌아오고, 호출하는 쪽이 "결과가 없다" 를
        // 확인할 수 있다.
        bool bHasValid = false;
        for ( const TaskFuture<T>& future : listFuture )
        {
            if ( future.isValid() )
            {
                bHasValid = true;
                break;
            }
        }

        if ( bHasValid == false )
            return TaskFuture<T>{};

        struct WhenAnyContext
        {
            atomic<bool>   _bTriggered{ false };
            TaskPromise<T> _promise{};
        };

        sw::shared_ptr<WhenAnyContext> pContext = sw::make_shared<WhenAnyContext>();

        for ( size_t futureIndex = 0; futureIndex < listFuture.size(); ++futureIndex )
        {
            if ( listFuture[futureIndex].isValid() == false )
                continue;

            listFuture[futureIndex].then( [pContext]( const T& result )
            {
                bool bExpected = false;
                if ( pContext->_bTriggered.compare_exchange_strong( bExpected, true ) )
                    pContext->_promise.setValue( result );
            } );
        }

        return pContext->_promise.getFuture();
    }

} // namespace sw
