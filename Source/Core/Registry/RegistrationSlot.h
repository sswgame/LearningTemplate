/**
 * @file RegistrationSlot.h
 * @brief 하나만 받는 정적 등록 칸 `RegistrationSlot<T>` 입니다. 다른 이미지(개발 도구 · 오디오 · 클라이언트)가 정적 등록자로 창구 하나를 걸고, 런타임은 칸만 읽는다.
 * @details 저장 · 겹침 · 전역 열거는 안의 `RegistrationList` 가 한다. 항목은 늘 칸 이름으로 올라, 둘째 등록은 목록이 겹친 이름으로 거절한다(핫 리로드는 옛 이미지를
 *          뗀 뒤 새 이미지를 붙인다). 칸이 더하는 것은 어느 스레드에서도 읽는 원자 사본(`get`)뿐이다. 목록은 잠금이 없어
 *          다른 스레드의 읽기가 경합이므로, 그 읽기를 형식으로 막으려고 칸을 따로 둔다. 걸기 · 떼기는 정적 초기화 · 모듈 언로드(게임 스레드)에서만 한다.
 *          언리얼은 이런 창구를 모듈 인터페이스(`IModularFeatures`)의 이름 표로 두지만, 하나만 받는 자리는 칸 하나로 충분하다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Registry/RegistrationList.h"

#include <atomic>

namespace sw
{
    /**
     * @class RegistrationSlot
     * @brief 항목 하나를 소유하지 않고 거는 칸입니다(수명은 등록한 쪽). 파일 머리말 참고.
     * @tparam T 거는 항목의 타입입니다. 함수 타입이면 칸은 함수 포인터를 든다(`RegistrationSlot<void( Policy& )>`).
     */
    template <typename T>
    class RegistrationSlot final
    {
    public:
        /** @param pSlotName 전역 열거 · 거절 로그에 나오는 칸 이름이고, 항목도 이 이름으로 목록에 오른다. 문자열 리터럴이어야 합니다. */
        explicit RegistrationSlot( const utf8* pSlotName )
            : _list{ pSlotName, RegistrationOrder::Insertion, true, TextCase::Exact, SW_DELEGATE_METHOD( RegistrationList<T>::ReleaseFunction, &RegistrationSlot::releaseBound, this ) }
            , _pItem{ nullptr }
            , _generation{ 0 }
        {
        }

        RegistrationSlot( const RegistrationSlot& )            = delete;
        RegistrationSlot& operator=( const RegistrationSlot& ) = delete;

        /** @brief 항목을 겁니다. 이미 다른 항목이 걸려 있으면 `DuplicateName`, 같은 항목이면 `AlreadyPresent` 입니다. */
        [[nodiscard]] RegistrationResult set( T* pItem )
        {
            const RegistrationResult result = _list.add( pItem, getListName() );
            publish();
            return result;
        }

        /** @brief `set` 하고 거절되면(`DuplicateName` · `NullItem`) 공용 오류 로그를 남깁니다. @param pWhat 등록 대상의 영문 이름(문자열 리터럴), @param name 로그에 나오는 등록 이름입니다. */
        RegistrationResult setLogged( T* pItem, const utf8* pWhat, string_view name )
        {
            const RegistrationResult result = set( pItem );
            reportRegistrationRejected( result, pWhat, name );
            return result;
        }

        /**
         * @brief 항목을 걸고 그 걸기를 소유하는 구독을 돌려줍니다. 구독이 풀리면 뗀다. 거절(`DuplicateName` · `NullItem`)이면 공용 오류 로그를 남기고 빈 구독입니다.
         * @param pWhat 등록 대상의 영문 이름(문자열 리터럴)입니다. 같은 항목을 다시 걸면(`AlreadyPresent`) 빈 구독이다 — 먼저 받은 구독이 쥔다.
         */
        [[nodiscard]] Subscription bind( T* pItem, const utf8* pWhat )
        {
            Subscription subscription = _list.addSubscribed( pItem, pWhat, getListName() );
            publish();
            return subscription;
        }

        /** @brief 그 항목이 걸려 있으면 뗍니다. 뗐으면 true 입니다. 다른 항목은 건드리지 않습니다. */
        [[nodiscard]] bool reset( T* pItem )
        {
            const bool bRemoved = _list.remove( pItem );
            publish();
            return bRemoved;
        }

        /** @brief 걸린 항목입니다. 없으면 nullptr 입니다. 어느 스레드에서도 부를 수 있습니다. */
        T* get() const { return _pItem.load( std::memory_order_acquire ); }
        /**
         * @brief 개발 구성이면 반드시 걸려 있어야 하는 창구의 항목입니다. 배포 구성은 그 개발 모듈을 짓지 않아 nullptr 이다.
         * @details 개발 구성에서 비었으면 멈춘다. 개발 모듈(EngineDev 등)을 링크하지 않은 호스트가 검사를 조용히 건너뛰지 않게 한다.
         */
        T* getDevRequired() const
        {
            T* const pItem = get();
#if !defined( SW_SHIPPING )
            if ( pItem == nullptr )
                reportDevRegistrationMissing( getListName() );
#endif
            return pItem;
        }
        /** @brief 걸기 · 떼기마다 오르는 번호입니다(목록 세대의 원자 사본). 어느 스레드에서도 읽는다. */
        uint32 getGeneration() const { return _generation.load( std::memory_order_acquire ); }
        /** @brief 칸 이름입니다. */
        const utf8* getListName() const { return _list.getListName(); }

    private:
        /** @brief 목록의 지금 항목과 세대를 원자 사본으로 옮깁니다. */
        void publish()
        {
            _pItem.store( _list.getCount() > 0 ? _list.getAt( 0 ) : nullptr, std::memory_order_release );
            _generation.store( _list.getGeneration(), std::memory_order_release );
        }

        /** @brief `bind` 의 구독 해제입니다. 떼고 원자 사본도 고친다(목록의 기본 해제는 빼기만 해 `get` 이 뗀 항목을 남긴다). */
        void releaseBound( T* pItem ) { (void)reset( pItem ); }

    private:
        RegistrationList<T> _list;       ///< 걸린 항목 · 이름(게임 스레드에서만 만진다)
        std::atomic<T*>     _pItem;      ///< 걸린 항목의 원자 사본(`get`)
        std::atomic<uint32> _generation; ///< `getGeneration`
    };
} // namespace sw

/**
 * @brief 하나만 받는 칸을 함수 지역 정적으로 돌려주는 함수 @p getName 을 정의합니다(.cpp 에서). 함수 정적 가변 변수는 이 매크로와
 *        `SW_DEFINE_REGISTRATION_LIST` 로만 둔다(린트 `function-statics`). 나머지 런타임 상태는 엔진 · 에디터 서브시스템이 든다.
 * @param T 거는 항목의 타입입니다. @param pSlotName 칸 이름(문자열 리터럴)입니다.
 */
#define SW_DEFINE_REGISTRATION_SLOT( getName, T, pSlotName )  \
    ::sw::RegistrationSlot<T>& getName()                      \
    {                                                         \
        static ::sw::RegistrationSlot<T> s_slot{ pSlotName }; \
        return s_slot;                                        \
    }
