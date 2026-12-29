/**
 * @file ChatScreen.h
 * @brief 채팅 화면입니다. `ChatLog` 의 기록에서 한 채널의 줄을 글로 보이고(새 줄이 오면 맨 아래로 내린다), 입력 줄의 글을 보내며, 마지막 보내기 결과를 상태 글에 적습니다(온라인 키트 U1).
 * @details 문서(`.ui.xml`)는 호출하는 게임이 경로를 준다(코드에 기본 경로가 없다). 문서가 갖춰야 할 위젯: 줄을 담을 가상 목록 `Lines`(`ListViewWidget`), 상태 글 `Status`, 입력 줄 `Input`(`TextInputWidget`),
 *          명령이 `Send` 인 단추와 `Close` 인 단추(견본: `Content/common/resource/ui/online/chat.ui.xml`). 기록이 길어도 보이는 줄만 위젯이 있다.
 *          보내기는 글을 요청으로 보낼 때 입력 줄을 비운다 — 서버가 거절하면(금칙어, 도배, 채팅 금지) 이유가 `Status` 에 적히고 글은 다시 쳐야 한다.
 *          화면은 요청을 직접 보내지 않고 모델로 보낸다(틱마다 `ChatLog::update` 로 받은 메시지를 반영한다). 모델이 먼저 사라지면 화면이 닫힌다(`WeakRef`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Engine/UI/Screen/UIModelScreen.h"

#include "Game/Framework/Kits/Feature/Online/Chat/Runtime/ChatLog.h"

namespace sw
{
    class UISubsystem;

    /**
     * @class ChatScreen
     * @brief 한 채널의 채팅 화면입니다.
     */
    REFLECT( Abstract )
    class SW_KIT_CLIENT_API ChatScreen : public UIModelScreen
    {
    public:
        REFLECT_BODY( Override );

        ChatScreen( const UIScreenDef& desc, unique_ptr<Widget> root );

        /** @brief 문서 @p documentPath 로 @p channelID 의 채팅 화면을 열고 모델을 연결합니다. 문서를 열지 못하면 무효 핸들입니다. */
        [[nodiscard]] static UIScreenHandle open( UISubsystem& ui, string_view documentPath, ChatLog& model, string_view channelID );

        /** @brief 화면 명령(`UIScreen::runCommand`)입니다. 입력 줄의 글을 모델로 보냅니다. */
        FUNCTION( Category = "Chat Command", Tooltip = "Send the input line to the channel" )
        void send();

    protected:
        optional<uint64> findModelRevision() const override;
        /** @brief 받은 메시지를 모델에 반영합니다. */
        void updateModel() override;
        void rebuild() override;

    private:
        friend struct ChatScreenTestAccess; ///< 테스트만 비공개 멤버를 본다

        /** @brief 보내기 결과를 상태 글로 바꿉니다. */
        [[nodiscard]] static string makeStatusText( const ChatServiceResult& result, Duration retryAfter );

    private:
        string           _channelID;
        WeakRef<ChatLog> _model;       ///< 모델은 게임 쪽이 소유한다 — 먼저 사라지면 화면이 닫힌다
        vector<string>   _listRowText; ///< 이 채널 줄의 글(판마다 다시 만든다) — 목록의 줄 위젯이 묶일 때 읽는다
    };
} // namespace sw
