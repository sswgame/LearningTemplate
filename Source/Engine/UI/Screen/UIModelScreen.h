/**
 * @file UIModelScreen.h
 * @brief 게임 쪽이 소유한 모델 하나를 약하게 빌려 비추는 화면의 뼈대입니다(목록 · 채팅 화면). 모델의 판 번호가 바뀔 때만 다시 그립니다.
 * @details 모델이 먼저 사라지면 화면이 닫힌다. 명령 `Close` 는 닫고, `Refresh` 는 모델에 다시 묻는다(묻는 모델이 없는 화면은 기반으로 넘긴다).
 *          상태 줄 뷰모델(`UIStatusViewModel`, 문서가 `{bind:_status}` 로 읽는다)을 든다. 언리얼 MVVM 의 뷰가 뷰모델 필드 알림으로만 다시 그리는 것과 같은 자리다.
 */
#pragma once
#include "Core/Base/AsyncLoadState.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Memory/Memory.h"

#include "Engine/Presentation/UIViewModel.h"
#include "Engine/UI/Screen/UIScreen.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @class UIStatusViewModel @brief 상태 줄 하나만 보이는 화면의 뷰모델입니다 — 문서가 `{bind:_status}` 로 읽는다(목록 화면의 불러오는 중 · 실패 · 빈 목록 글). */
    REFLECT()
    class SW_API UIStatusViewModel : public UIViewModel
    {
    public:
        REFLECT_BODY( Override );

        void setStatus( const string& text ) { (void)SW_SET_VIEW_MODEL_FIELD( _status, text ); }

    private:
        PROPERTY( DisplayName = "Status" )
        string _status{};
    };
} // namespace sw

namespace sw
{
    class ListViewWidget;

    /** @brief 목록 화면의 상태 글 키 한 벌입니다. 키는 부르는 쪽이 `SW_LOCKEYREF` 리터럴로 적는다(현지화 수집기가 그 자리를 본다). */
    struct UIListStatusKeys
    {
        const utf8* _pIdle;       ///< 아직 묻지 않았다
        const utf8* _pLoading;    ///< 받는 중이다
        const utf8* _pEmpty;      ///< 받았고 항목이 없다
        const utf8* _pReady;      ///< 받았고 항목이 있다
        const utf8* _pLoadFailed; ///< 받지 못했다 — 글이 `error`(오류 번호) 인자를 받는다
    };

    /**
     * @class UIModelScreen
     * @brief 약하게 빌린 모델을 판 번호로 다시 그리는 화면입니다.
     */
    REFLECT( Abstract )
    class SW_API UIModelScreen : public UIScreen
    {
    public:
        REFLECT_BODY( Override );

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

        /**
         * @brief 문서의 가상 목록 @p pName 을 찾습니다. 없으면 오류를 남기고 `markShown( revision )` 을 부른 뒤 nullptr 입니다(문서가 틀렸다 — 판이 바뀔 때까지 같은 오류를 되풀이하지 않는다).
         * @details `rebuild` 가 목록을 쓰기 전에 부른다. nullptr 이면 `rebuild` 는 그대로 돌아간다.
         */
        [[nodiscard]] ListViewWidget* findListView( const utf8* pName, uint64 revision );
        /**
         * @brief 받아 오는 목록 모델의 상태 글입니다. 받는 중 · 받지 못함 · 비었음 · 있음을 @p keys 한 벌로 가른다. 화면마다 같은 `switch` 를 되풀이하지 않는다.
         * @param bEmpty 받은 항목이 없다. @p errorCode 는 `Failed` 일 때 글의 `error` 인자다.
         */
        [[nodiscard]] static string makeListStatus( AsyncLoadState state, bool bEmpty, int64 errorCode, const UIListStatusKeys& keys );

    private:
        uint64            _shownRevision;
        uint8             _bBuilt : 1;
        UIStatusViewModel _viewModel; ///< 문서가 바인딩으로 읽는 글(`{bind:…}`) — 화면이 위젯 이름으로 찾아 쓰지 않는다
    };
} // namespace sw
