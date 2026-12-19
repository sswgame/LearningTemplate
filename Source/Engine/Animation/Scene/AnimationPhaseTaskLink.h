/**
 * @file AnimationPhaseTaskLink.h
 * @brief 컴포넌트가 같은 오브젝트의 유닛에 건 단계 작업 하나(유닛 포인터 + 등록 구독)입니다.
 */
#pragma once
#include "Core/Delegate/Subscription.h"

namespace sw
{
    class AnimationPhaseTaskTable;
    class SkeletalMeshComponent;

    /**
     * @class AnimationPhaseTaskLink
     * @brief 컴포넌트가 같은 오브젝트의 유닛(`SkeletalMeshComponent`)에 건 단계 작업 하나입니다. 애니메이터 · 표정 · 리타깃 · 걸음 워핑 · 포즈 수정자 · 래그돌이 같은 모양으로 쥔다.
     * @details 유닛이 먼저 사라지면 유닛이 표의 해제 훅을 부르고, 주인은 그 훅에서 `onMeshDetached` 로 넘긴다(표의 훅은 주인의 멤버 함수라야 한다).
     *          주인의 소멸자 · `onEndPlay` 는 `unlink` 를 직접 부른다. 다른 멤버가 죽기 전에 유닛에서 빠지게 하려는 것이다.
     *          유닛 헤더를 끌어오지 않으려고 `link` 의 유닛 형식을 템플릿 인자로 둔다. 부르는 `.cpp` 가 유닛 헤더를 본다.
     */
    class AnimationPhaseTaskLink
    {
    public:
        /** @brief @p pSkeletalMesh 에 @p owner 의 표 @p table 을 겁니다. 같은 유닛이면 아무것도 하지 않고 false, 바꿨으면(nullptr 로 바꾼 것 포함) 앞 등록을 놓고 true 입니다. */
        template <typename TOwner, typename TSkeletalMesh>
        bool link( TSkeletalMesh* pSkeletalMesh, const AnimationPhaseTaskTable& table, TOwner& owner )
        {
            static_assert( std::is_same_v<TSkeletalMesh, SkeletalMeshComponent>, "a phase task links to a SkeletalMeshComponent" );
            if ( pSkeletalMesh == _pSkeletalMesh )
                return false;
            unlink();
            _pSkeletalMesh = pSkeletalMesh;
            if ( pSkeletalMesh != nullptr )
                _registration = pSkeletalMesh->registerAnimationPhaseTask( table, owner );
            return true;
        }
        /** @brief 유닛에서 빠집니다. 유닛이 이미 사라졌으면 구독은 무효라 놓아도 아무것도 하지 않는다. */
        void unlink()
        {
            _registration.reset();
            _pSkeletalMesh = nullptr;
        }
        /** @brief 표의 해제 훅이 넘긴 유닛이 건 유닛이면 포인터를 놓습니다. */
        void onMeshDetached( const SkeletalMeshComponent& skeletalMesh )
        {
            if ( _pSkeletalMesh == &skeletalMesh )
                _pSkeletalMesh = nullptr;
        }
        /** @brief 건 유닛입니다. 걸지 않았거나 유닛이 사라졌으면 nullptr 입니다. */
        SkeletalMeshComponent* findSkeletalMesh() const { return _pSkeletalMesh; }

    private:
        SkeletalMeshComponent* _pSkeletalMesh{ nullptr };
        Subscription           _registration{};
    };
} // namespace sw
