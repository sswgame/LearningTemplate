/**
 * @file ScopedChainHead.h
 * @brief 등록 사슬의 머리를 만들 때 떼어 두고 소멸자에서 되돌리는 테스트 가드입니다(Tests 폴더라 배포에 없다).
 * @details 케이스가 사슬에 지역 등록자를 달거나(`pushFront`) 다른 이미지가 단 것을 걷어 가면(`takeAll`), 끝에 머리를 되돌려야 스택 객체가 사슬에 남지 않고
 *          다른 이미지의 등록자도 잃지 않는다. 손으로 끝 줄에서 `resetHead` 를 부르면 그 앞의 `SW_REQUIRE_*` 가 진 케이스에서 되돌림이 빠진다.
 */
#pragma once
#include "Core/Registry/RegistrationChain.h"

namespace sw::test
{
    template <typename T>
    class ScopedChainHead
    {
    public:
        explicit ScopedChainHead( RegistrationChain<T>& chain )
            : _chain{ chain }
            , _pSaved{ chain.getHead() }
        {
        }
        ~ScopedChainHead() { _chain.resetHead( _pSaved ); }

        ScopedChainHead( const ScopedChainHead& )            = delete;
        ScopedChainHead& operator=( const ScopedChainHead& ) = delete;

    private:
        RegistrationChain<T>& _chain;
        T* const              _pSaved;
    };
} // namespace sw::test
