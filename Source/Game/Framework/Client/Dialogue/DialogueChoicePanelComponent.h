/**
 * @file DialogueChoicePanelComponent.h
 * @brief 같은 오브젝트의 대화 러너가 선택을 기다리는 동안 선택지 줄을 보이는 클라이언트 컴포넌트입니다.
 * @details 줄 화면은 `RowPanelScreen` 을 다시 쓴다. 지문은 러너의 자막이 보이고 여기는 고르는 줄만 보인다(언리얼 대화 위젯의 응답 목록).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/Screen/UIOwnedScreen.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Client/Panel/RowPanelScreen.h"
#include "Game/Framework/Runtime/Character/Control/ICommandable.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class BitReader;
    class TickContext;

    /**
     * @class DialogueChoicePanelComponent
     * @brief 선택지마다 한 줄을 열고, 고른 줄을 러너의 `selectChoice` 로 넘깁니다. 선택이 끝나면(고르기 · 제한 시간 · 대화 중단) 닫습니다.
     */
    REFLECT( Category = "UI", DisplayName = "Dialogue Choice Panel", Tooltip = "Shows the choices of the dialogue runner on this object" )
    class SW_GAME_API DialogueChoicePanelComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit DialogueChoicePanelComponent( GameObject& owner );
        ~DialogueChoicePanelComponent() override;

        void onBeginPlay() override;
        void onEndPlay() override;
        void onTick( TickContext& context ) override;

        /** @brief 선택지 @p row 를 고릅니다(화면의 줄 · 개발 명령 · 시나리오가 같은 길을 쓴다). 화면이 닫혀 있거나 없는 줄이면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "UI", DevCommand )
        bool pickChoice( int32 row );
        /** @brief `ICommandable` 포트의 몸통입니다 — 재생이 기록된 고르기를 다시 냅니다. 재생하는 기계에 화면이 없어도 고른다. */
        void receiveCommand( BitReader& reader, const AcceptedGameCommand& accepted );

    private:
        /** @brief 러너의 선택지 @p row 를 고릅니다(라이브 · 재생이 함께 쓴다). */
        bool applyChoice( int32 row );
        void handleChoices( const vector<string>& listChoice );
        void handleRow( int32 row );
        void populateRows( vector<PanelRow>& outListRow );
        /** @brief 줄을 다시 그릴 때를 가르는 수입니다 — 선택 노드가 바뀌면 달라진다. */
        uint64 pollRevision();
        /** @brief 러너가 선택을 기다리면 화면을 열고, 아니면 닫습니다. 사람이 닫은 화면도 다시 연다(고르지 않으면 대화가 이어지지 않는다). */
        void updateScreen();

    private:
        PROPERTY( Category = "UI", DisplayName = "Panel Document", Required )
        AssetRef<UIDocumentAsset> _panelDocument{};
        PROPERTY( NoSave )
        UIOwnedScreen _screen;
        PROPERTY( NoSave )
        Subscription _choices; ///< 러너의 선택지 알림. 걸려 있는 동안 러너는 고를 화면이 있다고 답한다(`hasChoiceView`). 문서를 못 열면 놓고 다시 열지 않는다
        PROPERTY( Interface = ICommandable )
        GameCommandReceiverPort<DialogueChoicePanelComponent> _commandReceiverPort{ *this };
    };
} // namespace sw
