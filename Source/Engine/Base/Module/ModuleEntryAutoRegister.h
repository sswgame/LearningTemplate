/**
 * @file ModuleEntryAutoRegister.h
 * @brief 등록 줄 하나를 엔진 서비스 범위의 레지스트리에 붙이고 떼는 정적 등록자입니다.
 * @details 등록자 네 벌(개발 명령 · HUD 섹션 · 입력 맵 · 일괄 틱)이 같은 `attach` · `detach` 를 손으로 적던 것을 한 벌로 둔다. 레지스트리는 등록을 소유하는 구독을 돌려주는
 *          `subscribeEntry` 하나를 낸다. 올리기 · 내리기 쌍은 받지 않는다(그 꼴은 거절된 줄을 떼지 않으려고 깃발을 따로 들어야 했다).
 *          멤버 함수 포인터를 템플릿 인자로 받지 않는다. Windows 에서 다른 모듈이 보는 레지스트리 함수는 dllimport 라 그 주소가 상수식이 아닐 수 있다.
 */
#pragma once
#include "Core/Delegate/Subscription.h"
#include "Core/Registry/ModuleObjectAutoRegister.h"
#include "Core/Subsystem/SubsystemCollection.h"

namespace sw
{
    /**
     * @brief 줄 @p TEntry 하나의 정적 등록자입니다. 링크 때 목록에 달리고, 모듈을 올릴 때 붙고 내리기 전에 뗍니다(`ModuleObjectAutoRegister`).
     * @tparam TRegistry `Subscription subscribeEntry( TEntry& )`(거절하면 빈 구독)를 내는 서브시스템입니다. 붙일 때 받은 구독을 들고 뗄 때 놓는다.
     *          거절된 줄은 빈 구독이라 떼어도 같은 이름의 먼저 온 줄을 건드리지 않는다.
     *          거절 사유는 레지스트리가 모두 로그로 남긴다(`RegistrationUtil::reportRejected`). 여기서는 사유를 몰라 남기지 않는다(겹친 이름이 두 번 찍힌다).
     * @tparam TEntry 레지스트리에 넘길 값입니다. 정적 줄의 포인터이거나, 레지스트리가 주소를 드는 줄 자체입니다(이 등록자가 들고 있어 붙은 동안 옮겨지지 않는다).
     */
    template <typename TRegistry, typename TEntry>
    class ModuleEntryAutoRegister final : public ModuleObjectAutoRegister
    {
    public:
        explicit ModuleEntryAutoRegister( const TEntry& entry ) noexcept // 정적 등록자 계약: 던질 길은 메모리 부족뿐이다(`StaticAutoRegisterSite`)
            : _entry{ entry }
            , _subscription{}
        {
        }

        void attach( const ISubsystemLocator& scope ) override
        {
            TRegistry& registry = ISubsystemLocator::getSubsystemFrom<TRegistry>( &scope );
            _subscription.reset(); // 다시 붙일 때 앞 등록을 먼저 놓는다. 쥔 채 올리면 같은 줄이라 빈 구독을 받는다
            _subscription = registry.subscribeEntry( _entry );
        }

        void detach( const ISubsystemLocator& /*scope*/ ) override { _subscription.reset(); }

    private:
        TEntry               _entry;
        mutable Subscription _subscription; ///< `subscribeEntry` 의 등록. 정적 `const` 등록자(`SW_STATIC_REGISTRATION`)도 모듈 등록이 붙이고 뗄 때 고친다
    };
} // namespace sw
