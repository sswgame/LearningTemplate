/**
 * @file UIPreviewLogic.h
 * @brief UI 미리보기 패널(`UIPreviewPanel`)의 판단입니다 — 해상도 견본 → 뷰포트, 이미지 맞춤 · 점 옮기기, 위젯 트리 줄. ImGui 를 모른다(EditorTest 가 테스트한다).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/CoreFwd.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"

#include "Engine/Data/Serialization/Compose/AssetFieldWrite.h"
#include "Engine/UI/WidgetTree/UIReply.h"
#include "Engine/UI/WidgetTree/WidgetGeometry.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct PropertyInfo;
    struct TypeInfo;
    struct UIAnimation;
    struct UIResolutionPreset;
    struct UIScaleSettings;
    struct WidgetLayoutSlot;

    class AssetTagSet;
    class BoxPanel;
    class GridPanel;
    class hashed_string;
    class PanelWidget;
    class TypeRegistry;
    class UIAnimationPlayer;
    class UIScreen;
    class UIDocumentCacheSubsystem;
    class Widget;
    class WidgetTree;
} // namespace sw

namespace sw::editor
{
    /** @brief 캔버스 자식의 슬롯 손잡이 하나입니다(디자이너). */
    struct UIPreviewSlotHandle
    {
        const utf8* _pName{ nullptr };           ///< 자동화 태그 · 위젯 id
        float2      _anchor{};                   ///< 선택 상자 안의 자리(0 = 왼 · 위, 1 = 오른 · 아래)
        float2      _minMask{};                  ///< 끈 거리를 `_offsetMin` 에 더하는 축(1 · 0)
        float2      _maxMask{};                  ///< 끈 거리를 `_offsetMax` 에 더하는 축
        bool        _bLockedByAutoSize{ false }; ///< 크기를 내용이 정하는 슬롯에서는 끌 수 없다
    };

    /** @brief 슬롯 손잡이들입니다. 가운데는 옮기기, 나머지는 그 변만 옮깁니다. 손잡이를 더하면 멤버 한 줄입니다(`StructRows` 로 돈다). */
    struct UIPreviewSlotHandles
    {
        UIPreviewSlotHandle _move{
            "move", float2{0.5f, 0.5f},
            float2{1.0f, 1.0f},
            float2{1.0f, 1.0f},
            false
        };
        UIPreviewSlotHandle _left{
            "left", float2{0.0f, 0.5f},
            float2{1.0f, 0.0f},
            float2{0.0f, 0.0f},
            false
        };
        UIPreviewSlotHandle _top{
            "top", float2{0.5f, 0.0f},
            float2{0.0f, 1.0f},
            float2{0.0f, 0.0f},
            false
        };
        UIPreviewSlotHandle _right{
            "right", float2{1.0f, 0.5f},
            float2{0.0f, 0.0f},
            float2{1.0f, 0.0f},
            true
        };
        UIPreviewSlotHandle _bottom{
            "bottom", float2{0.5f, 1.0f},
            float2{0.0f, 0.0f},
            float2{0.0f, 1.0f},
            true
        };
    };
    inline constexpr UIPreviewSlotHandles kUIPreviewSlotHandles{};

    /**
     * @brief 캔버스 슬롯의 앵커 프리셋입니다(UMG 디자이너의 앵커 드롭다운). 아홉 점 앵커와 가로 · 세로 · 전체 늘이기입니다.
     * @details 가로 늘이기는 세로 가운데, 세로 늘이기는 가로 가운데에 앵커를 둔다. 드롭다운의 이름은 표시 이름이다(`EditorWidgets::comboEnum`).
     */
    ENUM( Data = "UIPreviewAnchorValues" )
    enum class UIPreviewAnchorPreset : uint8
    {
        TopLeft           ENUMERATOR( DisplayName = "Top Left", Data = {
                                                                    {0.0f, 0.0f},
                                                                    {0.0f, 0.0f}
        } ),
        TopCenter         ENUMERATOR( DisplayName = "Top Center", Data = {
                                                                      {0.5f, 0.0f},
                                                                      {0.5f, 0.0f}
        } ),
        TopRight          ENUMERATOR( DisplayName = "Top Right", Data = {
                                                                     {1.0f, 0.0f},
                                                                     {1.0f, 0.0f}
        } ),
        CenterLeft        ENUMERATOR( DisplayName = "Center Left", Data = {
                                                                       {0.0f, 0.5f},
                                                                       {0.0f, 0.5f}
        } ),
        Center            ENUMERATOR( DisplayName = "Center", Data = {
                                                                  {0.5f, 0.5f},
                                                                  {0.5f, 0.5f}
        } ),
        CenterRight       ENUMERATOR( DisplayName = "Center Right", Data = {
                                                                        {1.0f, 0.5f},
                                                                        {1.0f, 0.5f}
        } ),
        BottomLeft        ENUMERATOR( DisplayName = "Bottom Left", Data = {
                                                                       {0.0f, 1.0f},
                                                                       {0.0f, 1.0f}
        } ),
        BottomCenter      ENUMERATOR( DisplayName = "Bottom Center", Data = {
                                                                         {0.5f, 1.0f},
                                                                         {0.5f, 1.0f}
        } ),
        BottomRight       ENUMERATOR( DisplayName = "Bottom Right", Data = {
                                                                        {1.0f, 1.0f},
                                                                        {1.0f, 1.0f}
        } ),
        StretchHorizontal ENUMERATOR( DisplayName = "Stretch Horizontal", Data = {
                                                                              {0.0f, 0.5f},
                                                                              {1.0f, 0.5f}
        } ),
        StretchVertical   ENUMERATOR( DisplayName = "Stretch Vertical", Data = {
                                                                            {0.5f, 0.0f},
                                                                            {0.5f, 1.0f}
        } ),
        StretchAll        ENUMERATOR( DisplayName = "Stretch All", Data = {
                                                                       {0.0f, 0.0f},
                                                                       {1.0f, 1.0f}
        } ),
        Count,
    };

    /** @brief 앵커 프리셋 하나의 앵커 값입니다(부모 크기 비율, 0~1). */
    struct UIPreviewAnchorValues
    {
        float2 _anchorMin{};
        float2 _anchorMax{};
    };

    /** @brief 위젯 트리 목록의 줄 하나입니다(문서 순서). */
    struct UIPreviewWidgetRow
    {
        string   _label{}; ///< "타입 #이름"(이름이 없으면 타입만)
        WidgetID _widget{ kInvalidWidgetID };
        uint32   _depth{ 0 }; ///< 루트 = 0
    };

    class EditorListFilter;

    /**
     * @struct UIPreviewPointerInput
     * @brief 입력 흉내 한 프레임의 포인터 입력입니다. 뷰가 에디터 입력에서 읽어 UI 단위로 옮겨 넘깁니다(모델은 에디터 입력을 모른다).
     */
    struct UIPreviewPointerInput
    {
        static constexpr uint32 kButtonCount = 3; ///< 왼쪽 · 오른쪽 · 가운데 순서

        float2  _position{};                  ///< UI 단위 포인터 위치
        float32 _wheel{ 0.0f };               ///< 이번 프레임의 휠
        bool    _bHovered{ false };           ///< 포인터가 이미지 위에 있다
        bool    _arrPressed[kButtonCount]{};  ///< 이번 프레임에 누른 버튼
        bool    _arrReleased[kButtonCount]{}; ///< 이번 프레임에 뗀 버튼
    };

    /**
     * @class UIPreviewPointerTracker
     * @brief 입력 흉내의 포인터 판단입니다 — 에디터 포인터 한 프레임을 UI 포인터 이벤트로 옮깁니다(트리를 모른다).
     * @details 게임 창의 포인터와 같은 규칙이다. 미리보기에서 누른 버튼만 Up 을 보내고(다른 패널에서 누른 채 이미지 위에서 놓으면 위젯은 Up 을 받지 않고 저장도 막히지 않는다),
     *          누른 동안은 이미지 밖에서도 위치를 보내며(슬라이더를 끌다 벗어나도 따라온다), 밖에서 놓으면 호버를 비운다.
     */
    class UIPreviewPointerTracker
    {
    public:
        /** @brief 입력 흉내 한 프레임에 트리로 보낼 것입니다(`UIPreviewPointerTracker::step` 의 결과). */
        struct Plan
        {
            vector<UIPointerEvent> _listEvent{};          ///< 차례대로 보낼 이벤트
            bool                   _bMoved{ false };      ///< 포인터가 움직였다(탐색 방식을 끈다)
            bool                   _bClearHover{ false }; ///< 이벤트를 보낸 뒤 호버를 비운다
            bool                   _bMutates{ false };    ///< 위젯 값을 바꿀 수 있는 입력이다(누름 · 뗌 · 휠 — 저장을 막는다)
        };

        UIPreviewPointerTracker();

        /** @brief 한 프레임의 입력을 받아 보낼 이벤트를 돌려줍니다. */
        [[nodiscard]] Plan step( const UIPreviewPointerInput& input );
        /** @brief 누름 · 안에 있음을 잊습니다(트리를 새로 지었거나 입력 흉내를 껐다). */
        void reset();
        /** @brief 포인터가 안에 있음만 잊습니다 — 다음 프레임이 Move 를 다시 보내 호버를 새 구조로 다시 잡습니다(위젯이 붙거나 떨어졌다). */
        void clearPointerInside() { _bInside = SW_FALSE; }
        /** @brief 포인터를 @p position 으로 옮겼다고 적습니다(확인 입력 흉내가 포커스 위젯 가운데로 옮겼다). */
        void recordPosition( const float2& position ) { _lastPosition = position; }

    private:
        float2 _lastPosition; ///< 마지막으로 보낸 위치(UI 단위)
        uint8  _pressedMask;  ///< 미리보기에서 누른 채인 버튼(비트 — `UIPreviewPointerInput` 순서)
        uint8  _bInside : 1;  ///< 포인터가 이미지 위에 있었다
    };

    /**
     * @struct UIPreviewLogic
     * @brief 미리보기 패널이 부르는 순수 함수들입니다(유니티 UI Builder · UMG 디자이너의 미리보기 해상도 · 위젯 계층 창에 해당합니다).
     */
    REFLECT( DevReflect )
    struct UIPreviewLogic
    {
        REFLECT_BODY( DevReflect );
        /**
         * @brief 고른 위젯의 부모 패널이 읽는 슬롯 필드 그룹입니다(디자이너의 Slot 필드가 이것만 보여 준다 — UMG 디자이너가 부모 패널의 슬롯 타입만 보여 주는 것과 같다).
         * @details 슬롯은 모든 패널의 필드를 한 구조체(`WidgetLayoutSlot`)에 모았으므로, 패널 종류마다 슬롯 타입을 두지 않고 "어느 그룹을 보이는지" 만 고른다.
         */
        struct SlotParams
        {
            bool _bPaddingAlignment{ false }; ///< 여백 · 가로/세로 정렬(캔버스 밖의 모든 패널)
            bool _bBoxSize{ false };          ///< 크기 규칙 · 채우기 비율(상자 패널)
            bool _bGrid{ false };             ///< 행 · 열 · 넓이(격자 패널)
            bool _bCanvas{ false };           ///< 앵커 · 오프셋 · 자동 크기 · 커지는 쪽 · z 순서(캔버스 패널)
            bool _bSizeOverride{ false };     ///< 크기 덮어쓰기 · 최소 · 최대(부모가 있으면 모두)
        };

        /**
         * @brief 견본 @p resolution 을 게임과 같은 배율 규칙(@p uiScaleSettings)으로 UI 뷰포트로 만듭니다 — 사용자 배율 @p userScale 을 곱하고 각 변을 물리 크기의
         *        @p safeZoneRatio 만큼 안쪽으로(안전 영역 보기). 견본은 엔진 표(`UIResolutionPresetTable`)의 한 줄입니다.
         */
        static UIViewport makeViewport( const UIScaleSettings& uiScaleSettings, const UIResolutionPreset& resolution, float32 userScale, float32 safeZoneRatio );
        /**
         * @brief 견본을 90 도 돌립니다(가로 ↔ 세로). 크기를 맞바꾸고 안전 여백도 따라 돌린다 — 세로의 위(노치)는 시계 방향으로 돌리면 오른쪽이 된다.
         * @details 휴대 기기의 방향 전환과 같다(Android `Surface.ROTATION_90` · 유니티 Device Simulator 의 회전, 기억).
         */
        static UIResolutionPreset rotatePreset( const UIResolutionPreset& resolution );
        /**
         * @brief 트리를 다시 지은 뒤 되돌리기 세대를 올려야 하면 true 입니다. 처음 지은 트리 · 바깥 편집으로 다시 읽은 트리는 올리고(옛 항목의 순서 번호가 다른 문서를 가리킨다),
         *        이 창이 저장한 글을 다시 읽은 트리(@p bAwaitingOwnSave)는 저장한 그 트리와 같은 문서라 올리지 않는다.
         * @details 올리면 저장 뒤의 되돌리기가 모두 아무 일도 하지 않으면서 위치만 옮긴다(언리얼 · 유니티는 저장이 Undo 기록을 끊지 않는다).
         */
        [[nodiscard]] static bool needsNewEditGeneration( bool bRebuilt, bool bAwaitingOwnSave ) { return bRebuilt == false || bAwaitingOwnSave == false; }
        /** @brief 크기 @p imageSize 의 이미지를 @p available 안에 비율을 지켜 맞춘 크기입니다(늘리지 않는다 — 1 배가 상한). */
        static float2 fitImage( const float2& imageSize, const float2& available );
        /** @brief 그린 이미지 위의 점 @p imagePoint(이미지 왼쪽 위 원점, 그린 크기 @p drawSize)를 UI 단위 점으로 옮깁니다. */
        static float2 mapImageToUI( const float2& imagePoint, const float2& drawSize, const UIViewport& viewport );
        /** @brief UI 단위 사각형 @p rect 를 그린 이미지 위 사각형(이미지 왼쪽 위 원점)으로 옮깁니다. */
        static UIRect mapUIToImage( const UIRect& rect, const float2& drawSize, const UIViewport& viewport );
        /** @brief 트리의 위젯을 문서 순서로 한 줄씩(깊이 · "타입 #이름") 모읍니다. */
        static void collectWidgetRows( const WidgetTree& tree, vector<UIPreviewWidgetRow>& outListRow );
        /**
         * @brief 검색어 @p filter 에 맞는 줄과 그 조상 줄의 번호(문서 순서)를 @p outListOrdinal 에 담습니다. 조상을 남겨 깊이가 유지됩니다(UMG 계층 창의 검색과 같다).
         */
        static void filterWidgetRows( const vector<UIPreviewWidgetRow>& listRow, const EditorListFilter& filter, vector<uint32>& outListOrdinal );
        /** @brief UI 점 @p point 아래의 맨 위(문서 순서로 마지막) 보이는 위젯입니다. 없으면 무효입니다. */
        static WidgetID findWidgetAt( const WidgetTree& tree, const float2& point );
        /** @brief 보이는 위젯의 화면 사각형(UI 단위, 문서 순서)을 모읍니다 — 레이아웃 사각형 겹쳐 그리기입니다. */
        static void collectVisibleBounds( const WidgetTree& tree, vector<UIRect>& outListBounds );
        /** @brief 안전 영역 사각형(UI 단위)입니다. 여백이 없으면 false 입니다. */
        [[nodiscard]] static bool tryGetSafeZoneRect( const UIViewport& viewport, UIRect& outRect );
        /** @brief 미리보기 렌더 텍스처 경로를 @p outPath 에 씁니다 — 크기마다 다르다(렌더 텍스처 크기는 처음 만들 때 정해진다). 프레임마다 부르므로 칸을 다시 쓴다. */
        static void makeTargetPath( const UIViewport& viewport, string& outPath );

        // --- 언어 고르기 ---------------------------------------------------------------
        /** @brief 미리보기 언어를 "게임 언어 그대로" 로 두는 값입니다(빈 코드). */
        static constexpr const utf8* kGameLanguage = "";
        /**
         * @brief 언어 콤보의 코드 목록입니다. 첫 줄은 게임 언어 그대로(`kGameLanguage`), 이어서 @p listAvailable 의 실제 문화권을 사전순으로, 끝에 의사 문화권(`qps_ploc`,
         *        `qps_plocm`)을 둡니다. 의사 문화권은 @p listAvailable 에 없어도 넣고 중복은 한 번만 넣습니다(Dev 빌드에서만 `getAvailableLanguages` 가 내놓는다).
         */
        static void makeLanguageChoices( const vector<string>& listAvailable, vector<string>& outListCode );
        /** @brief @p code(정규 표기)가 의사 문화권(`qps_ploc`, `qps_plocm`)이면 true 입니다. 화면에서 번역이 아니라 원문 변환 글을 보인다는 표시에 씁니다. */
        static bool isPseudoLanguage( string_view code );

        // --- 위젯 고르기 · 속성 고치기 ---------------------------------------------------------------
        /** @brief 위젯 번호 @p id 의 문서 순서 번호입니다. 트리에 없으면 비어 있습니다. 문서를 다시 읽으면 위젯 번호가 바뀌므로 고른 위젯을 번호로 이어 갑니다. */
        static optional<uint32> findWidgetOrdinal( const WidgetTree& tree, const WidgetID& id );
        /** @brief 이미 문서 순서로 모아 둔 위젯 목록 @p listWidget(`WidgetTree::collectWidgetsInDocumentOrder`)에서 찾는 같은 일입니다. 한 프레임에 여러 번 물을 때 트리를 다시 훑지 않는다. */
        static optional<uint32> findWidgetOrdinal( const vector<Widget*>& listWidget, const WidgetID& id );
        /** @brief 문서 순서 번호 @p ordinal 의 위젯 번호입니다. 범위 밖이면 무효입니다. */
        static WidgetID findWidgetByOrdinal( const WidgetTree& tree, uint32 ordinal );
        /** @brief 위젯의 프로퍼티 @p name (기반 타입 것 포함)입니다. 없으면 nullptr 입니다. */
        static const PropertyInfo* findWidgetProperty( const Widget& widget, const hashed_string& name );
        /** @brief 프로퍼티의 지금 값을 문서에 쓰는 텍스트(XML 속성 값과 같은 형태)로 돌려줍니다. */
        static string formatWidgetProperty( const Widget& widget, const PropertyInfo& prop );
        /**
         * @brief 텍스트 @p text 를 프로퍼티 값으로 쓰고 위젯에 알립니다(`Widget::notifyPropertyWritten` — 세터와 같은 제한 · 무효화). 읽지 못하면 false 이고 값은 그대로입니다.
         * @details 되돌리기와 다시 하기가 이 함수로 값을 되돌린다. 그리드의 편집도 같은 알림을 거치므로 화면은 어느 쪽이든 같은 경로로 다시 그려진다.
         */
        [[nodiscard]] static bool applyWidgetProperty( Widget& widget, const PropertyInfo& prop, string_view text );
        /**
         * @brief 미리보기 화면 @p screen 을 문서 텍스트로 씁니다(`UIDocumentWriter`) — 저장할 파일의 내용입니다. 문서 @p documentPath 는 @p documents 에서 읽습니다.
         * @details 스타일 시트 목록은 화면이 아니라 문서 @p documentPath 의 것이다. 화면의 목록은 조각 문서의 시트까지 모은 것이라 그대로 쓰면 조각의 시트가 이 문서로 복사된다.
         *          애니메이션은 화면의 재생기가 가진 문서 애니메이션을 그대로 쓴다.
         * @return 문서 텍스트. 문서나 루트가 없으면 그 까닭입니다.
         */
        [[nodiscard]] static expected<string> makeDocumentText( UIDocumentCacheSubsystem& documents, const UIScreen& screen, string_view documentPath, AssetFieldWrite fieldWrite );
        // --- 디자이너: 팔레트 · 끌어 놓기 · 슬롯 손잡이 ---------------------------------------------------------------
        /**
         * @brief 팔레트 목록입니다 — 만들 수 있는(추상이 아닌) 위젯 타입을 이름순으로 담습니다(`Widget` 의 모든 파생 타입, 게임 모듈의 위젯 포함).
         * @details 위젯 타입이 늘면 목록도 는다. 타입 레지스트리가 아는 것이 곧 팔레트라 따로 테이블을 두지 않는다(유니티 UI Builder 의 Library, UMG 의 Palette 와 같다).
         */
        static void collectPaletteTypes( const TypeRegistry& registry, vector<const TypeInfo*>& outListType );
        /**
         * @brief 놓은 위치 @p pTarget 이 받을 패널을 고릅니다 — 패널이면 그 패널(자식 끝에), 아니면 그 위젯의 부모(그 위젯 바로 뒤에)입니다. 둘 다 없으면 루트가 패널일 때 루트입니다.
         * @param outIndex 새 위젯이 들어갈 자식 번호입니다.
         */
        static PanelWidget* findDropContainer( WidgetTree& tree, Widget* pTarget, uint32& outIndex );
        /** @brief @p type 의 위젯을 만들어 문서 순서 번호 @p parentOrdinal 인 패널의 @p index 번째에 끼웁니다. 못 끼우면 nullptr 입니다(패널이 아니거나, 패널이 깊이 상한 `Widget::kTreeLimits` 에 닿았거나, 타입을 만들 수 없다). */
        static Widget* insertWidget( WidgetTree& tree, const TypeInfo& type, uint32 parentOrdinal, uint32 index );
        /** @brief 문서 순서 번호 @p parentOrdinal 인 패널의 @p index 번째 자식을 분리해 소유권을 돌려줍니다(지우거나 되돌릴 때 다시 끼운다). 없으면 빈 포인터입니다. */
        static unique_ptr<Widget> detachWidget( WidgetTree& tree, uint32 parentOrdinal, uint32 index );
        /** @brief 위젯 @p widget 과 그 아래 트리가 차지하는 바이트입니다 — 위젯마다 동적 타입의 크기(`TypeInfo::_size`)를 더한다. 지운 트리를 쥔 되돌리기 단계가 바이트 한도에 적는다. */
        static uint64 measureWidgetBytes( const Widget& widget );
        /** @brief 분리한 위젯을 같은 위치에 다시 끼웁니다(지우기 되돌리기). 못 끼우면 nullptr 입니다. */
        static Widget* attachWidget( WidgetTree& tree, unique_ptr<Widget> widget, uint32 parentOrdinal, uint32 index );
        /** @brief 위젯의 슬롯을 손잡이로 고칠 수 있으면 true 입니다 — 부모가 캔버스 패널(앵커와 오프셋)일 때입니다. */
        static bool canEditSlotByHandle( const Widget& widget );
        /** @brief 위젯 @p widget 의 부모 패널 종류로 Slot 필드에 보일 필드 그룹을 고릅니다. 부모가 없으면(루트) 모두 false 입니다. */
        static SlotParams findSlotProperties( const Widget& widget );
        /**
         * @brief 손잡이 @p handle 을 UI 단위 @p deltaUI 만큼 끈 결과를 슬롯에 적용합니다. 가운데는 두 오프셋을 함께, 변은 그 변의 오프셋만 옮깁니다(자동 크기이면 오른쪽 · 아래 오프셋은 쓰이지 않아 옮기지 않는다).
         * @return 슬롯이 바뀌었으면 true 입니다.
         */
        [[nodiscard]] static bool applySlotDrag( WidgetLayoutSlot& inoutSlot, const UIPreviewSlotHandle& handle, const float2& deltaUI );
        /** @brief 사각형 @p box 위 손잡이 @p handle 의 가운데입니다. 옮기기는 사각형 가운데, 나머지는 그 변의 가운데입니다. */
        static float2 getSlotHandleCenter( const UIPreviewSlotHandle& handle, const UIRect& box );
        /** @brief 슬롯의 앵커와 똑같은 프리셋입니다. 맞는 것이 없으면 비어 있습니다. */
        [[nodiscard]] static optional<UIPreviewAnchorPreset> findAnchorPreset( const WidgetLayoutSlot& slot );
        /** @brief 위젯의 지금 사각형을 부모 왼쪽 위 원점으로 옮깁니다(`applyAnchorPreset` 의 입력). 부모가 있어야 합니다. */
        static UIRect makeParentLocalRect( const Widget& widget );
        /**
         * @brief 앵커를 프리셋 @p preset 으로 바꾸고, 위젯이 화면에서 제자리에 머물도록 오프셋을 다시 채웁니다(UMG 의 기본 동작 — 앵커만 옮기고 위치는 지킨다).
         * @param localRect 위젯의 지금 사각형(부모 왼쪽 위 원점, UI 단위)입니다. 자동 크기도 실제 크기가 들어오므로 오른쪽 · 아래 오프셋까지 맞게 채워진다.
         *        슬롯의 안쪽 여백(`_padding`)은 이 사각형 바깥에 있다 — 슬롯 사각형은 여백을 도로 더한 것이다.
         * @param parentSize 부모 캔버스의 크기(UI 단위)입니다.
         * @return 슬롯이 바뀌었으면 true 입니다.
         */
        [[nodiscard]] static bool applyAnchorPreset( WidgetLayoutSlot& inoutSlot, UIPreviewAnchorPreset preset, const UIRect& localRect, const float2& parentSize );

        // --- 디자이너: 상자 순서 · 격자 셀 손잡이 ---------------------------------------------------------------
        /** @brief 위젯의 부모가 상자나 격자라 옮기기 손잡이(끌어 놓기로 순서 · 칸을 바꾼다)를 띄울 수 있으면 true 입니다. */
        static bool canEditLayoutByHandle( const Widget& widget );
        /**
         * @brief 상자 @p box 의 자식 @p child 를 점 @p point(화면 UI 단위)에 놓을 때의 번호입니다. 자식 사각형의 상자 축 가운데와 비교합니다.
         * @return 순서가 바뀌면 true 입니다. 자식이 아니거나 제자리면 false 입니다.
         */
        [[nodiscard]] static bool tryGetBoxReorder( const BoxPanel& box, const Widget& child, const float2& point, uint32& outFromIndex, uint32& outToIndex );
        /** @brief 점 @p point(화면 UI 단위)가 놓인 격자 칸을 슬롯에 씁니다. 슬롯이 바뀌면 true 입니다. */
        [[nodiscard]] static bool applyGridDrop( const GridPanel& grid, WidgetLayoutSlot& inoutSlot, const float2& point );
        /**
         * @brief 위젯을 형제 사이에서 @p delta 칸 옮길 번호입니다(계층 창의 위 · 아래 옮기기).
         * @return 옮길 수 있으면 true 입니다. 루트이거나 형제 끝을 넘으면 false 입니다.
         */
        [[nodiscard]] static bool tryGetSiblingMove( const Widget& widget, int32 delta, uint32& outFromIndex, uint32& outToIndex );
        /** @brief 재생기가 든 문서의 애니메이션 목록입니다. */
        static const vector<UIAnimation>& getAnimations( const UIAnimationPlayer& player );
        /** @brief 화면을 지은 문서 변형의 태그입니다. 비면 엔진 태그로 지었다. */
        static const AssetTagSet& getAssetTagOverride( const UIScreen& screen );
        /** @brief 시간 막대 줄입니다 — "0.25 / 1.00 s". */
        static string makeTimeLabel( float32 time, Duration duration );

    private:
        /** @brief 위젯과 조상이 모두 보이면 true 입니다. 접힌 조상 아래의 기하는 지난 배치라 고르거나 그리지 않습니다. */
        FUNCTION( TestCallable )
        static bool isVisibleInTree( const Widget& widget );
        /** @brief 문서 순서 번호 @p ordinal 의 위젯이 패널이면 그 패널입니다. 패널이 아니거나 범위 밖이면 nullptr 입니다. */
        FUNCTION( TestCallable )
        static PanelWidget* findPanelByOrdinal( WidgetTree& tree, uint32 ordinal );
        /** @brief 앵커 프리셋 @p preset 의 앵커 값입니다. 범위 밖이면 좌상(0, 0)입니다. */
        FUNCTION( TestCallable )
        static UIPreviewAnchorValues getAnchorPreset( UIPreviewAnchorPreset preset );
        /**
         * @brief 상자 패널에서 끄는 점 @p point 가 들어갈 위치입니다 — 자식 가운데(@p listChildCenter, 상자 축 좌표, 자식 순서)가 @p point 보다 작은 자식 수입니다.
         * @details 끄는 자식 자신도 목록에 있다. 분리한 뒤의 번호는 `findReorderIndex` 가 고친다. 마지막 자식의 가운데가 첫 자식보다 작으면(RTL 거울 등) 거꾸로 놓인 것으로
         *          보고 가운데가 @p point 보다 큰 자식 수를 센다.
         */
        FUNCTION( TestCallable )
        static uint32 findBoxInsertIndex( const vector<float32>& listChildCenter, float32 point );
        /** @brief 자식 @p fromIndex 를 분리하고 끼울 번호입니다 — 사이 위치 @p insertIndex(떼기 전 번호)가 자신 뒤면 하나 당깁니다. */
        FUNCTION( TestCallable )
        static uint32 findReorderIndex( uint32 fromIndex, uint32 insertIndex );
        /**
         * @brief 격자에서 점 @p point 가 속한 줄(행이나 열) 번호입니다. @p listTrackStart 는 줄마다 시작 좌표(오름차순), @p trackEnd 는 마지막 줄의 끝입니다.
         * @details 첫 줄 앞이면 0, @p trackEnd 를 넘으면 줄 수(새 줄)입니다. 줄이 없으면 0 입니다.
         */
        FUNCTION( TestCallable )
        static uint32 findGridTrack( const vector<float32>& listTrackStart, float32 trackEnd, float32 point );
        /**
         * @brief 줄 크기 @p listTrackSize(트랙 순서)와 간격 @p spacing 으로 줄마다 시작 좌표(첫 줄 0)와 마지막 줄의 끝을 채웁니다.
         * @details 크기는 배치가 정한 값(`GridPanel::getArrangedColumnSizes` · `getArrangedRowSizes`)이다 — 자식 사각형으로 추정하지 않으므로 걸친 칸이 줄을 흐리지 않고
         *          자식 없는 줄도 제 폭을 가져 끌어 놓을 수 있다.
         */
        FUNCTION( TestCallable )
        static void makeGridTrackStarts( const vector<float32>& listTrackSize, float32 spacing, vector<float32>& outListTrackStart, float32& outTrackEnd );
        /**
         * @brief 화면 점 @p screenPoint(UI 단위)가 놓인 격자 @p grid 의 칸입니다. 격자 로컬로 되돌리고 RTL 거울이면 x 를 뒤집어 배치의 줄과 비교합니다.
         * @return 렌더 변환이 퇴화해 로컬로 되돌릴 수 없으면 false 입니다.
         */
        [[nodiscard]] FUNCTION( TestCallable )
        static bool tryGetGridCell( const GridPanel& grid, const float2& screenPoint, uint32& outRow, uint32& outColumn );
    };
} // namespace sw::editor
