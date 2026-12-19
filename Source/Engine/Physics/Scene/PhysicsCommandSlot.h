/**
 * @file PhysicsCommandSlot.h
 * @brief 물리 컴포넌트 하나의 입력 칸(`PhysicsPoseStorageSubsystem` 의 명령 저장소)을 컴포넌트 수명 동안 쥐는 형식입니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"

namespace sw
{
    class PhysicsComponent;
    template <typename TCommand>
    struct PhysicsCommandPage;

    /**
     * @class PhysicsCommandSlot
     * @brief 만들 때 입력 칸을 받고 소멸할 때 놓습니다. `edit` 은 칸을 잠그고 @p function( TCommand& ) 을 부릅니다(아무 스레드).
     * @details 캐릭터 컨트롤러 3D · 2D 와 바퀴 차가 칸 받기 · 놓기 · 잠금 편집을 같은 꼴로 따로 적던 자리다. 생성자 · 소멸자는
     *          `PhysicsPoseStorageSubsystem.cpp` 가 입력 종류 셋으로 명시 인스턴스화하고, `edit` 은 페이지 정의가 필요해 `PhysicsPoseStorageSubsystem.h` 에 둔다.
     */
    template <typename TCommand>
    class PhysicsCommandSlot
    {
    public:
        explicit PhysicsCommandSlot( PhysicsComponent* pOwner );
        ~PhysicsCommandSlot();

        PhysicsCommandSlot( const PhysicsCommandSlot& )            = delete;
        PhysicsCommandSlot& operator=( const PhysicsCommandSlot& ) = delete;

        /** @brief 입력 칸을 잠그고 @p function( TCommand& ) 을 부릅니다(읽기도 이 길로 한다). */
        template <typename TFunction>
        void edit( TFunction&& function ) const;

    private:
        PhysicsCommandPage<TCommand>* _pPage; ///< 칸이 든 페이지(저장소가 소멸할 때까지 그 자리다)
        uint32                        _slot;  ///< 칸 번호(컴포넌트 수명 동안 그대로)
    };

    struct CharacterCommand3D;
    struct CharacterCommand2D;
    struct VehicleDriverInput;

    // 생성자 · 소멸자는 PhysicsPoseStorageSubsystem.cpp 한 곳에서 인스턴스화해 내보낸다(`RigidBodyMotion` 과 같은 꼴).
    extern template class SW_API_EXTERN_TEMPLATE PhysicsCommandSlot<CharacterCommand3D>;
    extern template class SW_API_EXTERN_TEMPLATE PhysicsCommandSlot<CharacterCommand2D>;
    extern template class SW_API_EXTERN_TEMPLATE PhysicsCommandSlot<VehicleDriverInput>;
} // namespace sw
