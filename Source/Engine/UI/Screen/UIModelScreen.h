/**
 * @file UIModelScreen.h
 * @brief 게임 쪽이 소유한 모델 하나를 약하게 빌려 비추는 화면의 뼈대입니다(목록 · 채팅 화면). 모델의 판 번호가 바뀔 때만 다시 그립니다.
 * @details 모델이 먼저 사라지면 화면이 닫힌다. 명령 `Close` 는 닫고, `Refresh` 는 모델에 다시 묻는다(묻는 모델이 없는 화면은 기반으로 넘긴다).
 *          상태 줄 뷰모델(`UIStatusViewModel`, 문서가 `{bind:_status}` 로 읽는다)을 든다. 언리얼 MVVM 의 뷰가 뷰모델 필드 알림으로만 다시 그리는 것과 같은 자리다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Memory/Memory.h"

#include "Engine/Presentation/UIStatusViewModel.h"
#include "Engine/UI/Screen/UIScreen.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class UIModelScreen
     * @brief 약하게 빌린 모델을 판 번호로 다시 그리는 화면입니다.
     */
    REFLECT( Abstract )
    class SW_API UIModelScreen : public UIScreen
    {
    public:
        REFLECT_BODY();

        const TypeInfo* getTypeInfo() const override;
        UIModelScreen( const UIScreenDef& desc, unique_ptr<Widget> root );
        ~UIModelScreen() override;

        /** @brief `Close` 는 닫고, `Refresh` 는 `refreshModel` 로 다시 묻습니다. 그 밖은 기반으로 넘깁니다. */
        bool onCommand( const hashed_string& command, Widget& source ) override;
        /** @brief 모델이 사라졌으면 닫고, 아니면 `updateModel` 뒤 판 번호가 바뀌었을 때 `rebuild` 합니다. */
        void onTick( float32 deltaSeconds ) override;

    protected:
        /** @brief 모델의 판 번호입니다. 모델이 사라졌으면 비어 있고 화면이 닫힌다. */
        virtual optional<uint64> findModelRevision() const = 0;
        /** @brief 틱마다 모델이 받은 알림을 반영하게 합니다. 알림이 없는 모델은 할 일이 없다. */
        virtual void updateModel() {}
        /** @brief `Refresh` 명령으로 모델에 다시 묻습니다. 묻는 모델이 없는 화면은 false 이고 명령은 기반으로 넘어간다. */
        virtual bool refreshModel() { return false; }
        /** @brief 모델을 줄과 상태 글로 그립니다. 끝에 `markShown` 을 부른다. 문서가 틀려 못 그렸어도 불러서 같은 오류를 프레임마다 되풀이하지 않는다. */
        virtual void rebuild() = 0;

        /** @brief 판 @p revision 을 그렸습니다. 판이 다시 바뀔 때까지 `rebuild` 를 부르지 않습니다. */
        void               markShown( uint64 revision );
        UIStatusViewModel& getStatusViewModel() { return _viewModel; }

    private:
        uint64            _shownRevision;
        uint8             _bBuilt : 1;
        UIStatusViewModel _viewModel; ///< 문서가 바인딩으로 읽는 글(`{bind:…}`) — 화면이 위젯 이름으로 찾아 쓰지 않는다
    };
} // namespace sw
