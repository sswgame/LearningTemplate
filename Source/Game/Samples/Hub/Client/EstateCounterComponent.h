/**
 * @file EstateCounterComponent.h
 * @brief 거점 경영 화면입니다. 농부 폰에 붙고, 누른 줄을 거점 디렉터(`EstateGameModeComponent`)의 명령으로 넘깁니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/Screen/UIOwnedScreen.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Client/Panel/RowPanelScreen.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class EstateGameModeComponent;

    /**
     * @class EstateCounterComponent
     * @brief 거점 · 일꾼 · 창고 · 작업 · 대화를 줄 목록으로 보이고 고르게 합니다.
     */
    REFLECT( Category = "UI", DisplayName = "Estate Counter", Tooltip = "Opens the estate management screen of the farm" )
    class EstateCounterComponent : public Component
    {
    public:
        REFLECT_BODY();

        explicit EstateCounterComponent( GameObject& owner );
        ~EstateCounterComponent() override;

        void onBeginPlay() override;
        void onEndPlay() override;
        void onTick( TickContext& context ) override;

        /** @brief 거점 화면을 엽니다. 이미 열렸거나 거점 디렉터가 없으면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "UI", Exec ) bool openEstate();
        /** @brief 화면의 줄 @p row 를 누릅니다(개발 명령 · 시나리오도 이 길로 고른다). */
        [[nodiscard]] FUNCTION( Category = "UI", Exec ) bool pickEstateRow( int32 row );
        /** @brief 지금 줄 목록을 만듭니다. */
        void buildRows( vector<PanelRow>& outListRow );

        FUNCTION( Watch = "EstateScreen.Open", Tooltip = "Whether the estate screen of the target is open" )
        bool isScreenOpen() const { return _screen.find() != nullptr; }

    private:
        EstateGameModeComponent* findDirector() const;
        void                     handleRow( int32 row );

    private:
        PROPERTY( Category = "UI", DisplayName = "Panel Document" )
        AssetRef<UIDocumentAsset> _panelDocument{};
        PROPERTY( Category = "Input", DisplayName = "Open Button", Tooltip = "Pawn button that opens the screen (empty: none)" )
        hashed_string _openButton{};
        PROPERTY( Category = "Scene", DisplayName = "Game Mode", Tooltip = "Object with the EstateGameModeComponent" )
        GameObjectHandle _gameMode{};
        PROPERTY( Transient )
        UIOwnedScreen _screen;
        PROPERTY( Transient )
        optional<int32> _openIndex;
    };
} // namespace sw
