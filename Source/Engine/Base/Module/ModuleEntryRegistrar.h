/**
 * @file ModuleEntryRegistrar.h
 * @brief 등록 줄 하나를 엔진 서비스 범위의 레지스트리에 붙이고 떼는 정적 등록자입니다.
 * @details 등록자 네 벌(개발 명령 · HUD 섹션 · 입력 맵 · 일괄 틱)이 같은 `attach` · `detach` · `_bRegistered` 를 손으로 적었다. 레지스트리는 등록을 소유하는 구독을 돌려주는
 *          `subscribeEntry` 하나나, 옛 꼴 `registerEntry` · `unregisterEntry` 한 쌍을 낸다. 사용처가 모두 `subscribeEntry` 로 옮겨지면 옛 꼴을 지운다.
 *          멤버 함수 포인터를 템플릿 인자로 받지 않는다. Windows 에서 다른 모듈이 보는 레지스트리 함수는 dllimport 라 그 주소가 상수식이 아닐 수 있다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Registry/ModuleObjectRegistrar.h"
#include "Core/Subsystem/SubsystemCollection.h"

#include <type_traits>
#include <utility>

namespace sw
{
    namespace internal
    {
        /** @brief 레지스트리 @p TRegistry 가 `Subscription subscribeEntry( TEntry& )` 를 내는지입니다(`ModuleEntryRegistrar` 가 올리는 꼴을 고른다). */
        template <typename TRegistry, typename TEntry, typename = void>
        struct HasSubscribeEntry : std::false_type
        {
        };
        template <typename TRegistry, typename TEntry>
        struct HasSubscribeEntry<TRegistry, TEntry, std::void_t<decltype( std::declval<TRegistry&>().subscribeEntry( std::declval<TEntry&>() ) )>> : std::true_type
        {
        };
    } // namespace internal

    /**
     * @brief 줄 @p TEntry 하나의 정적 등록자입니다. 링크 때 목록에 달리고, 모듈을 올릴 때 붙고 내리기 전에 뗍니다(`ModuleObjectRegistrar`).
     * @tparam TRegistry `Subscription subscribeEntry( TEntry& )`(거절하면 빈 구독)를 내는 서브시스템입니다. 붙일 때 받은 구독을 들고 뗄 때 놓는다.
     *          옛 꼴은 `bool registerEntry( TEntry& )`(거절하면 false) · `void unregisterEntry( TEntry& )` 이고, 거절된 줄은 떼지 않는다(같은 이름의 먼저 온 줄을 건드리지 않게).
     *          거절 사유는 레지스트리가 모두 로그로 남긴다(`reportRegistrationRejected`). 여기서는 사유를 몰라 남기지 않는다(겹친 이름이 두 번 찍힌다).
     * @tparam TEntry 레지스트리에 넘길 값입니다. 정적 줄의 포인터이거나, 레지스트리가 주소를 드는 줄 자체입니다(이 등록자가 들고 있어 붙은 동안 옮겨지지 않는다).
     */
    template <typename TRegistry, typename TEntry>
    class ModuleEntryRegistrar final : public ModuleObjectRegistrar
    {
    public:
        explicit ModuleEntryRegistrar( const TEntry& entry )
            : _entry{ entry }
            , _subscription{}
            , _bRegistered{ SW_FALSE }
        {
        }

        void attach( const ISubsystemLocator& scope ) override
        {
            TRegistry& registry = getSubsystemFrom<TRegistry>( scope );
            if constexpr ( internal::HasSubscribeEntry<TRegistry, TEntry>::value )
            {
                _subscription.reset(); // 다시 붙일 때 앞 등록을 먼저 놓는다. 쥔 채 올리면 같은 줄이라 빈 구독을 받는다
                _subscription = registry.subscribeEntry( _entry );
            }
            else
            {
                _bRegistered = registry.registerEntry( _entry ) ? SW_TRUE : SW_FALSE;
            }
        }

        void detach( const ISubsystemLocator& scope ) override
        {
            if constexpr ( internal::HasSubscribeEntry<TRegistry, TEntry>::value )
            {
                (void)scope;
                _subscription.reset();
            }
            else
            {
                if ( _bRegistered == SW_TRUE )
                    getSubsystemFrom<TRegistry>( scope ).unregisterEntry( _entry );
                _bRegistered = SW_FALSE;
            }
        }

    private:
        TEntry       _entry;
        Subscription _subscription;    ///< `subscribeEntry` 꼴의 등록
        uint8        _bRegistered : 1; ///< 옛 꼴: 붙어 있는가
    };
} // namespace sw
