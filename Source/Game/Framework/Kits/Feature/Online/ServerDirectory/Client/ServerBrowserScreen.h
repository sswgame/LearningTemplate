/**
 * @file ServerBrowserScreen.h
 * @brief 서버 고르기 화면입니다. `ServerList` 의 서버 목록을 줄마다 단추 하나로 보이고, 받는 중이면 상태 글을 보이며, 고른 서버를 델리게이트로 알립니다.
 * @details 문서(`.ui.xml`)는 호출하는 게임이 경로를 준다(코드에 기본 경로가 없다). 문서가 갖춰야 할 위젯: 서버 줄을 담을 가상 목록 `Servers`(`ListViewWidget`), 상태 글 `Status`,
 *          명령이 `Refresh` 인 단추와 `Close` 인 단추(견본: `Content/common/resource/ui/online/server_picker.ui.xml`). 서버가 수천 개여도 보이는 줄만 단추가 있고, 고른 항목은 그 줄이 맡은 번호로 찾는다(명령 `Pick`).
 *          받을 수 없는 상태(`Open` 이 아닌 서버)의 단추는 눌리지 않는다. 목록이 비면 이유를 `Status` 에 적는다 — 빈 화면으로 두지 않는다.
 *          화면은 요청을 보내지 않고 모델을 읽는다. 모델이 먼저 사라지면 화면이 닫힌다(`WeakRef`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Memory/Memory.h"
#include "Core/Memory/WeakRef.h"

#include "Engine/UI/Screen/UIModelScreen.h"

#include "Game/Framework/Kits/Feature/Online/ServerDirectory/Runtime/ServerList.h"

namespace sw
{
    class UISubsystem;

    /**
     * @class ServerBrowserScreen
     * @brief 서버 목록 화면입니다.
     */
    REFLECT( Abstract )
    class SW_KIT_CLIENT_API ServerBrowserScreen : public UIModelScreen
    {
    public:
        REFLECT_BODY( Override );

        /** @brief 서버를 골랐을 때 불립니다. 화면은 곧 닫힌다. */
        using ServerSelectedDelegate = Delegate<void( const ServerListEntry& server )>;

        ServerBrowserScreen( const UIScreenDef& desc, unique_ptr<Widget> root );

        /**
         * @brief 문서 @p documentPath 로 화면을 열고 모델을 연결합니다. 문서를 열지 못하면 무효 핸들입니다. 모델이 한 번도 묻지 않았으면(`Idle`) @p type 로 목록을 묻습니다.
         */
        [[nodiscard]] static UIScreenHandle open( UISubsystem& ui, string_view documentPath, ServerList& model, string_view type, const ServerSelectedDelegate& onPicked );

        // 문서와 줄 단추가 내는 화면 명령이다(`UIScreen::runCommand`) — 명령을 더하면 여기 함수 하나를 더한다.
        /** @brief 누른 줄(`getCommandSource`)의 서버를 알리고 닫습니다. */
        FUNCTION( Category = "Server Browser Command", Tooltip = "Pick the server of the pressed row and close" )
        void pick();
        FUNCTION( Category = "Server Browser Command", Tooltip = "Ask the server list again" )
        void refresh();

    protected:
        optional<uint64> findModelRevision() const override;
        void             rebuild() override;

    private:
        /** @brief 줄 위젯(글 하나를 든 단추, 명령 `Pick`)을 만듭니다. 목록이 보이는 줄 수만큼 부릅니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static unique_ptr<Widget> makeRow();
        /** @brief 줄 위젯 @p row 가 서버 @p server 를 보이게 합니다. 받지 않는 서버의 단추는 끕니다. */
        FUNCTION( TestCallable )
        static void bindRow( Widget& row, const ServerListEntry& server );

    private:
        ServerSelectedDelegate _onPicked;
        string                 _type;
        WeakRef<ServerList>    _model; ///< 모델은 게임 쪽이 소유한다 — 먼저 사라지면 화면이 닫힌다
    };
} // namespace sw
