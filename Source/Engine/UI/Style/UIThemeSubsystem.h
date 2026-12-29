/**
 * @file UIThemeSubsystem.h
 * @brief 테마 목록, 지금 테마, 사용자 설정(gv_uiTheme) 추적을 맡고 화면의 스타일 세트를 테마 시트, 문서 시트 순서로 다시 짓습니다(엔진 범위 서브시스템 `UIThemes`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/Subsystem.h"
#include "Core/Subsystem/SubsystemSlot.h"

#include "Engine/Base/EngineFwd.h"
#include "Engine/Base/Subsystem/EngineSubsystemHost.h"
#include "Engine/Data/Asset/AssetRef.h"
#include "Engine/UI/Style/UIStyleSheetAssetType.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /** @struct UIThemeDef @brief 테마 하나입니다. 모든 화면의 문서 시트 앞에 적용할 시트들을 가집니다. */
    REFLECT()
    struct SW_API UIThemeDef
    {
        REFLECT_BODY();

        PROPERTY( InheritKey, DisplayName = "Name" )
        hashed_string _name{};
        PROPERTY( DisplayName = "Style Sheets" )
        vector<AssetRef<UIStyleSheetAsset>> _listStyleSheet{};
    };

    /**
     * @struct UIThemeCatalog
     * @brief 선택할 수 있는 테마들과 기본 테마입니다(언리얼 Slate 스타일 세트, Godot Theme 에 해당). `UIThemeSubsystem` 이 설정과 게임 내용에서 이름으로 고릅니다.
     */
    REFLECT()
    struct SW_API UIThemeCatalog
    {
        REFLECT_BODY();

        PROPERTY( DisplayName = "Default Theme" )
        hashed_string _defaultTheme{};
        PROPERTY( DisplayName = "Themes" )
        vector<UIThemeDef> _listTheme{};

        /** @brief 에셋 경로의 XML 을 읽습니다. 실패하면(파일이 없거나 모르는 키) 오류를 남기고 false 입니다. */
        [[nodiscard]] bool loadFromAsset( const AssetID& assetID );
        /** @brief 이름의 테마입니다. 없으면 nullptr 입니다. */
        const UIThemeDef* findTheme( const hashed_string& name ) const;
    };

    class UIDocumentCacheSubsystem;
    class UIScreen;

    /** @brief 지금 테마가 바뀌었다는 알림의 칸입니다. 화면을 가진 서비스(화면 스택 · 오프스크린 화면)가 걸고 자기 화면의 스타일 세트를 다시 짓습니다. */
    using UIThemeChangedEvent = MulticastDelegate<void()>;

    /**
     * @class UIThemeSubsystem
     * @brief 테마 고르기 규칙입니다(엔진 범위 서브시스템 `UIThemes`, `engine::EngineScopeUtil::getSubsystem<UIThemeSubsystem>()`). 목록을 받을 때 설정의 테마(없으면 기본 테마)를 고르고,
     *        설정이 바뀌면 따라가며, 모르는 이름은 거절합니다.
     * @details 화면 스택(`UISubsystem`)과 화면 스택 밖 화면(`UIOffscreenScreensSubsystem`)이 같은 테마를 보므로 화면 스택의 값 멤버가 아니다(언리얼 `FSlateStyleRegistry`,
     *          Godot `ThemeDB` 처럼 화면과 따로 선다). 테마가 바뀌면 `onThemeChanged` 로 알리고, 화면을 도는 일(모든 화면에 다시 적용)은 화면 목록을 가진 쪽이 한다.
     *          기동이 테마 목록(팩 설정 `_uiThemes` 가 가리키는 파일)을 읽는다 — 못 읽으면 데이터 오류라 기동 실패다.
     */
    REFLECT( DevReflect )
    class SW_API UIThemeSubsystem final : public Subsystem
    {
    public:
        REFLECT_BODY( DevReflect );
        UIThemeSubsystem();
        ~UIThemeSubsystem() override;

        // Subsystem — 기동이 테마 목록을 읽어 설정의 테마를 고른다.
        /** @brief 서브시스템 이름입니다. */
        SW_SUBSYSTEM_NAME( "UIThemes", MemoryTag::UI );
        static constexpr SubsystemHostMask kSubsystemHost = EngineSubsystemHost::kClient;
        SubsystemInitResult                initializeSubsystem() override;
        void                               shutdownSubsystem() override;
        /** @brief 팩 설정의 목록 경로를 읽고, 테마 시트를 스타일 시트 캐시에서 읽는다. 설정의 테마 이름은 사용자 설정이다. */
        span<const utf8* const> getSubsystemDependencies() const override;

        const UIThemeCatalog& getCatalog() const { return _catalog; }
        /** @brief 지금 테마입니다(없으면 빈 이름이며 문서 시트만 씁니다). */
        const hashed_string& getThemeName() const { return _themeName; }
        /**
         * @brief 게임 내용(미니게임 `MinigameDef::_uiTheme`)이 고른 테마를 겁니다. 빈 이름이면 풉니다. 목록에 없으면 오류를 남기고 false 이며 그대로 둡니다.
         * @details 사용자가 기본이 아닌 테마(고대비)를 골랐으면 그것이 이기고, 설정을 기본으로 되돌리면 건 테마가 보인다 — 접근성 설정이 연출보다 앞선다.
         */
        [[nodiscard]] bool setGameTheme( const hashed_string& name );
        /** @brief 사용자 설정 `gv_uiTheme` 이 지난번과 다르면 지금 테마를 다시 고릅니다(빈 값이거나 테마 목록이 없으면 그대로 둡니다). UI 갱신(`UISubsystem::update`)의 첫머리가 부릅니다. */
        void syncSetting();
        /** @brief 지금 테마가 바뀔 때마다 부르는 칸입니다(`add` 가 돌려준 구독을 든다). */
        UIThemeChangedEvent& onThemeChanged() { return _onThemeChanged; }
        /** @brief 화면의 스타일 시트를 화면의 테마(빈 이름이면 지금 테마) 시트, 화면 시트 순서로 다시 적용하고 트리 전체를 다시 맞추게 합니다. */
        void rebuildStyleResolver( UIScreen& screen ) const;

    private:
        /**
         * @brief 테마 @p name 을 지금 테마로 하고 `onThemeChanged` 로 알립니다(화면마다 테마 시트, 문서 시트 순서로 다시 적용한다). 목록에 없으면 경고하고 false 이며 지금 테마를 유지합니다.
         * @details 읽지 못한 시트는 오류를 남기고 제외한다(나머지 시트로 그린다). 고르는 차례(`findEffectiveTheme`)를 보지 않으므로 바깥에 열지 않는다 — 게임 내용은 `setGameTheme` 으로 건다.
         */
        [[nodiscard]] bool setTheme( const hashed_string& name );
        /** @brief 기억한 설정 값의 테마가 목록에 있으면 그 이름, 아니면 빈 이름입니다. */
        hashed_string findSettingTheme() const;
        /** @brief 지금 보여야 할 테마입니다: 기본이 아닌 설정 테마 → 게임 테마 → 기본 테마(목록에 없는 게임 테마는 건너뛴다). */
        hashed_string findEffectiveTheme() const;
        /** @brief 테마 @p themeName(빈 이름이면 지금 테마)의 서술입니다. 둘 다 비었거나 목록에 없으면 nullptr 입니다. */
        const UIThemeDef* findTheme( const hashed_string& themeName ) const;
        /**
         * @brief 테마 목록을 바꿉니다. 사용자 설정 `gv_uiTheme`(accessibility.uiTheme)의 테마가 목록에 있으면 그 테마로, 없으면 목록의 기본 테마로 바꿉니다.
         * @details 그 뒤 설정이 바뀌면 `syncSetting` 이 따라간다(모르는 이름이면 경고하고 지금 테마를 유지한다).
         */
        FUNCTION( TestCallable )
        void setCatalog( const UIThemeCatalog& catalog );

    private:
        UIThemeCatalog            _catalog;
        hashed_string             _themeName;      ///< 지금 테마입니다(없으면 빈 이름이며 문서 시트만 씁니다).
        hashed_string             _gameTheme;      ///< 게임 내용이 건 테마입니다(없으면 빈 이름, `setGameTheme`).
        string                    _setting;        ///< 마지막으로 본 `gv_uiTheme` 값입니다(바뀔 때만 테마를 고릅니다).
        UIDocumentCacheSubsystem* _pStyleSheets;   ///< 테마 · 문서 시트를 읽는 캐시(기동이 찾는다)
        UIThemeChangedEvent       _onThemeChanged; ///< 테마가 바뀐 알림(화면 스택 · 오프스크린 화면)

        SW_SUBSYSTEM_SLOT( UIThemeSubsystem, Required, GameVisible );
    };
} // namespace sw
