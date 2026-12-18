/**
 * @file UIModelWatch.h
 * @brief 게임 쪽이 소유한 모델을 약한 참조로 보는 화면의 틱 앞머리와 판 번호 대조입니다.
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Delegate/WeakRef.h"

#include "Engine/UI/Screen/UIScreen.h"

namespace sw
{
    /**
     * @class UIModelWatch
     * @brief 화면이 보이는 모델 @p TModel 과, 마지막으로 그린 모델 판 번호(`TModel::getRevision`)입니다.
     * @details 모델은 게임 쪽이 소유하고 화면은 약한 참조만 든다 — 모델이 먼저 사라지면 화면을 닫는다(언리얼 위젯이 약한 포인터로 대상을 잃으면 스스로 내리는 것과 같다).
     *          화면의 `onTick` 은 `findOrClose` 로 모델을 받고, `isStale` 이면 다시 그린 뒤 `markShown` 한다.
     */
    template <typename TModel>
    class UIModelWatch
    {
    public:
        UIModelWatch()
            : _model{}
            , _shownRevision{ 0 }
            , _bShown{ SW_FALSE }
        {
        }

        /** @brief @p model 을 봅니다. 다음 `isStale` 은 true 다. */
        void bind( TModel& model )
        {
            _model  = WeakRef<TModel>{ model };
            _bShown = SW_FALSE;
        }
        /** @brief 보는 모델입니다. 사라졌으면 nullptr 입니다. */
        TModel* get() const { return _model.get(); }
        /** @brief 보는 모델입니다. 사라졌으면(모델을 소유한 쪽이 먼저 내려갔다) @p screen 을 닫고 nullptr 입니다. */
        TModel* findOrClose( UIScreen& screen ) const
        {
            TModel* const pModel = _model.get();
            if ( pModel == nullptr )
                screen.close();
            return pModel;
        }
        /** @brief 아직 그리지 않았거나 모델 판 번호가 그린 뒤로 바뀌었으면 true 입니다. 모델이 사라졌으면 false 입니다. */
        bool isStale() const
        {
            const TModel* const pModel = _model.get();
            return pModel != nullptr && ( _bShown == SW_FALSE || pModel->getRevision() != _shownRevision );
        }
        /** @brief 지금 모델 판 번호를 그렸다고 적습니다. 문서가 틀려 그리지 못한 때도 부른다 — 프레임마다 같은 오류를 되풀이하지 않는다. */
        void markShown()
        {
            if ( const TModel* const pModel = _model.get() )
                _shownRevision = pModel->getRevision();
            _bShown = SW_TRUE;
        }

    private:
        WeakRef<TModel> _model;
        uint64          _shownRevision;
        uint8           _bShown : 1;
    };
} // namespace sw
