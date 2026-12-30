/**
 * @file FriendListScreen.h
 * @brief 친구 목록 화면입니다. `FriendList` 의 친구를 줄마다 글 하나로 보이고(계정, 접속 상태, 활동), 받는 중이면 상태 글을 보입니다.
 * @details 문서(`.ui.xml`)는 호출하는 게임이 경로를 준다(코드에 기본 경로가 없다). 문서가 갖춰야 할 위젯: 친구 줄을 담을 가상 목록 `Friends`(`ListViewWidget`), 상태 글 `Status`,
 *          명령이 `Refresh` 인 단추와 `Close` 인 단추(견본: `Content/common/resource/ui/online/friend_list.ui.xml`). 친구가 많아도 보이는 줄만 위젯이 있다.
 *          목록이 비거나 받지 못하면 이유를 `Status` 에 적는다 — 빈 화면으로 두지 않는다. 받은 신청이 있으면 `Status` 에 개수를 함께 적는다.
 *          화면은 요청을 보내지 않고 모델을 읽는다(틱마다 `FriendList::update` 로 알림을 반영한다). 모델이 먼저 사라지면 화면이 닫힌다(`WeakRef`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Memory/Memory.h"
#include "Core/Memory/WeakRef.h"

#include "Engine/UI/Screen/UIModelScreen.h"

#include "Game/Framework/Kits/Feature/Online/Social/Runtime/FriendList.h"

namespace sw
{
    class UISubsystem;

    /**
     * @class FriendListScreen
     * @brief 친구 목록 화면입니다.
     */
    REFLECT( Abstract )
    class SW_KIT_CLIENT_API FriendListScreen : public UIModelScreen
    {
    public:
        REFLECT_BODY( Override );

        FriendListScreen( const UIScreenDef& desc, unique_ptr<Widget> root );

        /** @brief 문서 @p documentPath 로 화면을 열고 모델을 연결합니다. 문서를 열지 못하면 무효 핸들입니다. 모델이 한 번도 묻지 않았으면(`Idle`) 목록을 묻습니다. */
        [[nodiscard]] static UIScreenHandle open( UISubsystem& ui, string_view documentPath, FriendList& model );

        /** @brief 화면 명령(`UIScreen::runCommand`)입니다. 모델에 목록을 다시 묻습니다. */
        FUNCTION( Category = "Friend List Command", Tooltip = "Ask the friend list again" )
        void refresh();

    protected:
        optional<uint64> findModelRevision() const override;
        /** @brief 받은 알림을 모델에 반영합니다. */
        void updateModel() override;
        void rebuild() override;

    private:
        /** @brief 줄 위젯(글 하나)을 만듭니다. 목록이 보이는 줄 수만큼 부릅니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static unique_ptr<Widget> makeRow();
        /** @brief 줄 위젯 @p row 가 친구 @p entry 를 보이게 합니다(계정, 접속 상태, 활동). */
        FUNCTION( TestCallable )
        static void bindRow( Widget& row, const SocialPresence& entry );

    private:
        WeakRef<FriendList> _model; ///< 모델은 게임 쪽이 소유한다 — 먼저 사라지면 화면이 닫힌다
    };
} // namespace sw
