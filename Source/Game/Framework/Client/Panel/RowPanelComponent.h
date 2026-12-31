/**
 * @file RowPanelComponent.h
 * @brief 줄 목록 화면(`RowPanelScreen`)을 하나 열어 쥐는 컴포넌트의 베이스입니다. 여는 조건 · 줄 · 줄 명령은 파생이 갖습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/string.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/Screen/UIOwnedScreen.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Client/Panel/RowPanelScreen.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class TextInputWidget;
    class TickContext;

    /**
     * @class RowPanelComponent
     * @brief 화면 문서와 연 화면을 쥡니다. 플레이가 끝나면 화면을 닫습니다.
     */
    REFLECT( Abstract, Category = "UI", DisplayName = "Row Panel", Tooltip = "Base of the components that open one row panel screen" )
    class SW_GAME_API RowPanelComponent : public Component
    {
    public:
        REFLECT_BODY();

        ~RowPanelComponent() override;

        void onEndPlay() override;

        /** @brief 연 화면이 아직 떠 있으면 true 입니다. */
        bool hasOpenScreen() const { return _screen.find() != nullptr; }
        /** @brief 연 화면의 글 칸에 @p text 를 넣습니다(사람이 친 것과 같은 자리 — 자동화가 씁니다). 화면이 닫혔거나 글 칸이 없으면 false 입니다. */
        [[nodiscard]] bool setInputText( string_view text );

    protected:
        explicit RowPanelComponent( GameObject& owner );

        /** @brief 앞 화면을 닫고 새로 엽니다. 인자는 `RowPanelScreen::openOwned` 와 같고 @p owner 는 이 컴포넌트입니다. 열지 못하면 false 입니다. */
        template <auto... kCallbacks, typename TOwner, typename... TRevision>
        [[nodiscard]] bool openPanelScreen( UISubsystem& ui, TOwner& owner, const TRevision&... revision )
        {
            _screen.reset();
            _screen = RowPanelScreen::openOwned<kCallbacks...>( ui, _panelDocument.path(), owner, revision... );
            return _screen.isHeld();
        }
        void closePanelScreen() { _screen.reset(); }
        /** @brief 연 화면입니다. 없으면 nullptr 입니다. */
        RowPanelScreen* findPanelScreen() const;
        /** @brief 연 화면의 글 칸 `Input`(`TextInputWidget`) 글입니다. 화면이 닫혔거나 글 칸이 없는 문서면 빈 글입니다. */
        string getInputText() const;

    private:
        /** @brief 연 화면의 글 칸입니다. 화면이 없거나 문서에 글 칸이 없으면 nullptr 입니다. */
        TextInputWidget* findInput() const;

    private:
        PROPERTY( Category = "UI", DisplayName = "Panel Document", Tooltip = "RowPanelScreen document of the screen", Required )
        AssetRef<UIDocumentAsset> _panelDocument{};
        PROPERTY( NoSave )
        UIOwnedScreen _screen;
    };

    /**
     * @class ButtonRowPanelComponent
     * @brief 폰의 버튼 `_openButton` 으로도 여는 줄 목록 화면입니다. 그 버튼이 있을 때만 틱합니다.
     */
    REFLECT( Abstract, Category = "UI", DisplayName = "Button Row Panel", Tooltip = "Base of the row panels that a pawn button opens" )
    class SW_GAME_API ButtonRowPanelComponent : public RowPanelComponent
    {
    public:
        REFLECT_BODY();

        ~ButtonRowPanelComponent() override;

        void onBeginPlay() override;
        void onTick( TickContext& context ) override;

    protected:
        explicit ButtonRowPanelComponent( GameObject& owner );

        /** @brief 버튼을 누른 틱 뒤에 불립니다. 이미 열려 있으면 아무 일도 하지 않습니다. */
        virtual void openFromButton() = 0;

    private:
        PROPERTY( Category = "Input", DisplayName = "Open Button", Tooltip = "Pawn button that opens the screen (empty: none)" )
        hashed_string _openButton{};
    };
} // namespace sw
