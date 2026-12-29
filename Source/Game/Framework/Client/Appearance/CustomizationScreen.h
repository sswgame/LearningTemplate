/**
 * @file CustomizationScreen.h
 * @brief 게임 안 캐릭터 꾸미기 화면입니다(심즈 · 소울 계열의 외형 편집, 언리얼 Mutable 의 매개변수 화면 자리).
 * @details 착용한 외형의 꾸미기 스키마(`*.customization.xml`)가 줄을 정한다 — 고르기 · 부착은 좌우 선택기(`RotatorWidget`), 값은 슬라이더, 견본이 있는 색은 선택기, 자유 색은
 *          R · G · B 슬라이더 셋이다. 줄 위젯의 이름은 매개변수 이름(색 채널은 `이름.r`)이다. 값은 바꾸는 즉시 외형 컴포넌트에 걸려 캐릭터에 보이고(`applyOptionValue` 류),
 *          `Apply` 는 그대로 닫고, 그 밖의 닫기(`Cancel` · 뒤로 · 옷장이 끝남 · 게임 인스턴스 끝)는 열 때의 선택을 다시 건다. 선택은 외형 컴포넌트 상태로 게임 세이브에 실린다.
 *          열려 있는 동안 외형에는 미리보기 값이 걸려 있어 세이브를 막는다(`SaveBlockList` 까닭 `customization`).
 *          문서가 갖출 것: 줄을 담을 패널 `Rows`, 명령 `Apply` · `Cancel` 단추(`Content/common/resource/ui/appearance/customization.ui.xml`).
 *          스키마 줄 아래에는 배치할 수 있는 피부 층(문신 · 흉터 · 바디 페인트)마다 켜기 선택기(`Mark.<id>`)와 위치 · 크기 · 각 슬라이더(`Mark.<id>.u` 등)가 선다. 여러 층을 함께 켤 수 있다.
 *          매개변수 · 항목의 보일 글은 현지화 키 `Customization.Param.<이름>` · `Customization.Option.<이름>` 이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Delegate/WeakRef.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/UI/Screen/UIScreen.h"

#include "Game/Framework/Runtime/Gameplay/Appearance/AppearanceSelection.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct CustomizationParamDef;
    struct CustomizationSchemaDef;
    class CharacterAppearanceComponent;
    class PanelWidget;
    class UISubsystem;
    class WardrobeComponent;

    REFLECT( Abstract )
    class SW_GAME_API CustomizationScreen : public UIScreen
    {
    public:
        REFLECT_BODY( Override );

        static constexpr const utf8* kRowsName = "Rows";
        /** @brief 슬라이더 한 걸음(범위에 대한 비율)입니다. 패드 · 키보드 네 번이면 끝에서 끝입니다. */
        static constexpr float32 kSliderStepFraction = 0.25f;

        CustomizationScreen( const UIScreenDef& desc, unique_ptr<Widget> root );
        ~CustomizationScreen() override;

        /** @brief 문서 @p documentPath 로 화면을 열고 @p user 의 외형을 겁니다. 문서를 열지 못하거나 `bind` 가 실패하면 무효 핸들입니다. */
        [[nodiscard]] static UIScreenHandle open( UISubsystem& ui, string_view documentPath, WardrobeComponent& wardrobe, GameObjectHandle user );

        // 문서의 단추가 내는 화면 명령이다. 명령 하나는 함수 하나이고 문서의 `_command` 글이 함수 이름이다(`UIScreen::runCommand`) — 명령을 더하면 여기 함수 하나를 더한다.
        FUNCTION( Category = "Customization Command", Tooltip = "Keep the picked values and close" )
        void apply();
        FUNCTION( Category = "Customization Command", Tooltip = "Restore the values the screen opened with and close" )
        void cancel();
        /** @brief 적용하지 않고 닫히면 바꾼 선택을 열 때의 값으로 되돌리고, 세이브 막기를 풉니다. */
        void onClosing() override;

    private:
        friend struct CustomizationScreenTestAccess; ///< 테스트만 비공개 멤버를 본다

        /**
         * @brief 지금 선택을 취소가 돌아갈 기준으로 잡고 줄을 짓습니다. `open` 이 올리기 전에 부릅니다.
         * @return 외형이 없거나 아직 조립 전이거나 스키마 · `Rows` 패널이 없으면 false 입니다(이유는 로그).
         */
        [[nodiscard]] bool bind( WardrobeComponent& wardrobe, GameObjectHandle user );

    private:
        /** @brief 색 채널이 아닌 줄의 채널 번호입니다. */
        static constexpr int32 kNoChannel = -1;

        /** @brief 화면의 줄 하나입니다. 위젯은 트리 소유다. */
        struct Row
        {
            Widget*       _pControl{ nullptr };
            hashed_string _parameter{};
            int32         _channel{ kNoChannel }; ///< 자유 색의 채널(0 r, 1 g, 2 b). 피부 층 줄이면 배치 칸 번호
            uint8         _bMark{ SW_FALSE };     ///< 피부 층 줄이면 `_parameter` 가 층 id 다
        };

        CharacterAppearanceComponent* findAppearance() const;
        /** @brief 착용한 외형의 스키마입니다. 데이터가 없으면 nullptr 입니다. */
        const CustomizationSchemaDef* findSchema( const CharacterAppearanceComponent& appearance ) const;
        void                          addRows( PanelWidget& panel, const CustomizationParamDef& param, const CustomizationValueSet& values );
        void                          addRow( PanelWidget& panel, const string& labelText, const string& widgetName, unique_ptr<Widget> control, const Row& row );
        void                          onChoiceChanged( size_t rowIndex, uint32 selected );
        void                          onSliderChanged( size_t rowIndex, float32 value );
        void                          addMarkRows( PanelWidget& panel, const CharacterAppearanceComponent& appearance );
        void                          onMarkToggled( size_t rowIndex, uint32 selected );
        void                          onMarkSliderChanged( size_t rowIndex, float32 value );
        /** @brief 지금 선택을 스키마의 지금 판 값으로 읽습니다. */
        CustomizationValueSet readValues( const CharacterAppearanceComponent& appearance, const CustomizationSchemaDef& schema ) const;
        /** @brief 조건이 꺼진 매개변수의 줄을 끕니다. */
        void refreshEnabled();
        /** @brief 적용하지 않은 변경을 되돌리고 세이브 막기를 풉니다. */
        void endPreview();

    private:
        vector<Row>                _listRow;
        vector<Subscription>       _listSubscription; ///< 줄 위젯의 값 알림 — 트리(기반 멤버)보다 먼저 풀린다
        WeakRef<WardrobeComponent> _wardrobe;         ///< 씬 소유 — 먼저 사라지면 아무것도 걸지 않는다
        AppearanceSelection        _baseline;         ///< 열 때의 선택(취소가 돌아갈 값)
        GameObjectHandle           _user;
        Subscription               _saveBlock; ///< 화면이 열린 동안의 세이브 막기
        uint8                      _bEdited;
    };
} // namespace sw
