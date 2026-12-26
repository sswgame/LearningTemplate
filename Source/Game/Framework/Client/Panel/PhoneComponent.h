/**
 * @file PhoneComponent.h
 * @brief 조작 캐릭터의 휴대폰입니다(GTA 의 연락처). 연락처를 고르면 그 게임 동작을 부릅니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/Gameplay/Behavior/FlagName.h"
#include "Engine/Gameplay/Behavior/GameActionCall.h"
#include "Engine/UI/Document/UIDocumentAsset.h"
#include "Engine/UI/Screen/UIOwnedScreen.h"
#include "Engine/World/Object/Component/Component.h"

#include "Game/Framework/Client/Panel/RowPanelScreen.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @brief 연락처 하나입니다. */
    REFLECT()
    struct SW_GAME_API PhoneContact
    {
        REFLECT_BODY();

        PROPERTY( Tooltip = "Contact name or localization key shown in the list", Meta = "Localizable" )
        string _name{};
        PROPERTY( Tooltip = "Flag that must be set before the contact answers (empty: always)" )
        FlagName _requiredFlag{};
        PROPERTY( Tooltip = "Game actions run when the contact is called, separated by ';'", Meta = "GameActionList" )
        string _actions{};
    };

    /**
     * @class PhoneComponent
     * @brief `_openButton` 으로 연락처 화면을 엽니다. 아직 열리지 않은 연락처는 꺼 둡니다.
     */
    REFLECT( Category = "UI", DisplayName = "Phone", Tooltip = "Opens the contact list; calling a contact runs its game actions" )
    class SW_GAME_API PhoneComponent : public Component
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( PhoneComponent );

        explicit PhoneComponent( GameObject& owner );
        ~PhoneComponent() override;

        void onBeginPlay() override;
        void onTick( TickContext& context ) override;
        void onEndPlay() override;

        /** @brief 연락처 화면을 엽니다. 이미 열렸으면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "UI", Exec ) bool openPhone();
        /** @brief 연락처 @p index 에 겁니다(화면의 줄 · 시나리오). 받지 않는 연락처면 false 입니다. */
        [[nodiscard]] FUNCTION( Category = "UI", Exec ) bool callContact( int32 index );
        /** @brief 지금 줄 목록을 만듭니다. */
        void populateRows( vector<PanelRow>& outListRow );

        FUNCTION( Watch = "Phone.Calls", Tooltip = "Number of calls answered since begin play" )
        int32 getCallCount() const { return _callCount; }

    private:
        void handleRow( int32 row );
        /** @brief 요구 플래그가 섰는지입니다. */
        bool isAvailable( const PhoneContact& contact ) const;

    private:
        PROPERTY( Category = "Phone", DisplayName = "Panel Document" )
        AssetRef<UIDocumentAsset> _panelDocument{};
        PROPERTY( Category = "Phone", DisplayName = "Open Button", Tooltip = "Pawn button that opens the phone (empty: opened by code only)" )
        hashed_string _openButton{};
        PROPERTY( Category = "Phone", DisplayName = "Contacts" )
        vector<PhoneContact> _listContact{};
        PROPERTY( Transient )
        vector<vector<GameActionCall>> _listCall; ///< `_listContact` 의 `_actions` 를 읽은 것
        PROPERTY( Transient )
        optional<int32> _openIndex;
        PROPERTY( Transient )
        UIOwnedScreen _screen;
        PROPERTY( Transient )
        int32 _callCount{ 0 };
    };
} // namespace sw
