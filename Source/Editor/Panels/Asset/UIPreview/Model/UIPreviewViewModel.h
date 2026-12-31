/**
 * @file UIPreviewViewModel.h
 * @brief UI 미리보기 패널(`UIPreviewPanel`)의 모델입니다 — 미리볼 문서 · 오프스크린 화면 · 보기 설정 · 고른 위젯 · 입력 흉내 · 애니메이션 · 편집 명령(되돌리기)과 저장.
 *        ImGui 를 모른다. 패널은 이것을 가지고 그리기만 한다(언리얼 에셋 편집기의 툴킷 · 뷰 분리, 유니티 UI Builder 의 문서 모델과 같은 선).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Time/Duration.h"

#include "Dev/Tools/Client/UI/UIResolutionPresetTable.h"

#include "Editor/Base/Job/EditorDocumentReadJob.h"
#include "Editor/Panels/Asset/UIPreview/Model/UIPreviewLogic.h"

#include "Engine/Data/Content/AssetID.h"
#include "Engine/Rendering/Graphics/RHI/RHIHandle.h"
#include "Engine/UI/Layout/UIScaleSettings.h"
#include "Engine/UI/Screen/UIScreenDef.h"
#include "Engine/UI/WidgetTree/UIFocusManager.h"
#include "Engine/UI/WidgetTree/UIPointerState.h"
#include "Engine/UI/WidgetTree/WidgetGeometry.h"

namespace sw
{
    struct PropertyInfo;
    struct TypeInfo;

    class CommandStack;
    class DataPath;
    class LocalizationSubsystem;
    class UIAnimationPlayer;
    class UIDocumentCacheSubsystem;
    class UIScreen;
    class UISubsystem;
    class UIThemeSubsystem;
} // namespace sw

namespace sw::editor
{
    class AssetWriter;

    class UIOffscreenScreensSubsystem;
    class UndoRecorder;

    /**
     * @class UIPreviewViewModel
     * @brief UI 미리보기의 상태와 명령입니다. 문서를 오프스크린 화면(`UIOffscreenScreensSubsystem::open`)으로 짓고, 보기 설정을 걸고, 고친 값을 되돌리기 항목으로 남기고, 문서로 씁니다.
     * @details 문서 dirty 는 패널(`EditorPanel`)이 가진 하나다 — 모델은 바뀔 때마다 `setDirtyListener` 로 받은 함수로 알린다(값을 따로 두지 않는다).
     *          되돌리기 항목은 모델을 `this` 로 쥔다. 모델이 든 기록기(`UndoRecorder`)가 사라지며 자기 항목을 스택에서 뺀다.
     *          트리가 새로 지어질 때마다 세대(`_generation`)가 올라 옛 항목이 새 트리에 값을 쓰지 않는다. 판단(뷰포트 · 끼우기 · 슬롯 끌기 …)은 `UIPreviewLogic` 이다.
     */
    class UIPreviewViewModel
    {
    public:
        /**
         * @struct WatchValues
         * @brief 패널이 마지막으로 그린 프레임에서 본 값입니다(자동화 감시 값 `Editor.UIPreview*` 가 읽는다). 창이 닫혔거나 문서가 없으면 `_bValid` 가 false 입니다.
         */
        struct WatchValues
        {
            bool    _bValid{ false };
            bool    _bDirty{ SW_FALSE };
            bool    _bRightToLeft{ SW_FALSE };   ///< 루트 위젯이 오른쪽에서 왼쪽 흐름으로 배치됐는지
            bool    _bHoveredFocusable{ false }; ///< 포인터 아래 위젯이 포커스를 받는 종류(버튼 …)인지
            bool    _bSelectedValid{ false };    ///< 고른 위젯이 있는지
            bool    _bAnimationPlaying{ false };
            bool    _bTextureReady{ false };      ///< 렌더 텍스처가 ImGui 에 등록돼 이미지가 보이는지
            bool    _bReloadedAfterSave{ false }; ///< 저장한 뒤 핫 리로드가 문서를 다시 읽어 트리를 새로 지었는지(저장이 파일까지 갔다는 증거)
            uint32  _widgetCount{ 0 };
            uint32  _firstTextBytes{ 0 };                              ///< 문서 순서로 첫 글 위젯의 화면 글자 UTF-8 바이트 수(언어를 바꾸면 길이가 달라진다)
            int32   _hoveredOrdinal{ constant::InvalidIndex::kInt32 }; ///< 포인터 아래 위젯의 문서 순서 번호, 없으면 -1
            int32   _focusedOrdinal{ constant::InvalidIndex::kInt32 }; ///< 포커스 위젯의 문서 순서 번호, 없으면 -1
            float32 _selectedOpacity{ 0.0f };                          ///< 고른 위젯의 불투명도
            float32 _animationTime{ 0.0f };                            ///< 고른 애니메이션의 지금 시각(재생 중이 아니면 0)
            uint32  _languageIndex{ 0 };                               ///< 언어 콤보에서 고른 줄(0 = 게임 언어)
            bool    _bSlotEditable{ false };                           ///< 고른 위젯의 슬롯을 손잡이로 고칠 수 있는지(부모가 캔버스 패널)
            float32 _selectedOffsetMinX{ 0.0f };                       ///< 고른 위젯의 슬롯 `_offsetMin._x`(손잡이로 옮기면 바뀐다)
            uint32  _paletteCount{ 0 };                                ///< 팔레트가 보이는 위젯 타입 수
            uint32  _slotEditCount{ 0 };                               ///< 적용된 슬롯 편집 수(캔버스 손잡이 · Slot 필드 · 상자 순서 · 격자 셀 손잡이, 되돌리기 항목 하나가 하나)
        };

        /** @brief 되돌리기는 패널 문서의 스택 @p documentStack 에 쌓는다(감사 E-3 — 패널보다 오래 살지 않는다). 미리볼 문서 경로는 문서 패널이 든다. */
        explicit UIPreviewViewModel( CommandStack& documentStack );
        /** @brief 처음 여는 문서입니다(에디터 도구 시드 EditorToolDefaults.json). 문서 패널의 기본 문서다. View 가 서비스 로케이터에 닿지 않게 Model 이 읽는다. */
        [[nodiscard]] static const DataPath& getDefaultDocument();
        ~UIPreviewViewModel();
        UIPreviewViewModel( const UIPreviewViewModel& )            = delete;
        UIPreviewViewModel& operator=( const UIPreviewViewModel& ) = delete;

        /** @brief 문서 dirty 가 바뀔 때 부를 함수입니다(패널의 `markDocumentDirty` · `clearDocumentDirty`). */
        void setDirtyListener( const Delegate<void( bool )>& listener ) { _onDirtyChanged = listener; }
        /** @brief 렌더 텍스처를 놓기 직전(화면을 다시 열거나 새 크기로 옮길 때)에 부를 함수입니다 — 뷰가 등록한 ImGui 텍스처를 먼저 놓는다. */
        void setTargetReleaseListener( const Delegate<void()>& listener ) { _onTargetReleasing = listener; }

        // --- 문서 · 화면 ---------------------------------------------------------------
        /**
         * @brief 미리보기를 닫습니다(고친 값을 버린다). 다음 `syncPreview` 가 받은 문서를 디스크에서 다시 짓습니다.
         * @details 패널이 문서 기반(`EditorDocumentPanel::loadDocument`)으로 부른다. 짓기는 그리기에서 하므로 읽기 결과는 오류 글(`getError`)로 알린다.
         */
        void openDocument();
        /**
         * @brief 문서 @p path 와 그 조각 · 스타일 시트 · 고른 테마의 시트, 해상도 견본 표를 워커에서 읽어 둡니다. 다 읽었으면(또는 읽을 것이 없으면) true 입니다.
         * @details 문서 패널의 `prepareDocumentRead` 가 그리기마다 묻는다. 읽은 문서와 시트는 UI 문서 캐시(`UIDocumentCacheSubsystem`)에 남아 다음 `syncPreview` 가 파일을 읽지 않고 트리만 짓는다.
         *          워커가 읽지 못한 것은 짓기가 다시 읽어 까닭을 알린다.
         */
        [[nodiscard]] bool prepareRead( string_view path );
        /**
         * @brief 문서 @p documentPath(문서 패널의 열린 경로) · 뷰포트가 바뀌었으면 오프스크린 화면을 다시 열고(크기가 바뀌면 렌더 텍스처 경로도), 이번 프레임의 보기를 겁니다.
         * @details 렌더 텍스처를 바꾸기 전에 `setTargetReleaseListener` 의 함수를 부릅니다.
         * @return 이번 부름이 화면을 새로 지었으면 true 입니다(지은 트리는 아직 재지 않았다 — 뷰는 내용을 다음 프레임부터 그린다).
         */
        [[nodiscard]] bool syncPreview( string_view documentPath );
        /** @brief 에디터 범위의 UI 시스템이 서 있으면 true 입니다. UI 시스템은 Model 안에서만 찾는다 — View 는 이 값만 본다(MVVM 계약). */
        [[nodiscard]] static bool isUIRunning();
        /** @brief 고른 언어에 맞는 문화권 관리자 사본을 만들고(게임 텍스트가 바뀌면 다시) 화면에 겁니다. */
        void syncLanguage();
        /** @brief 화면 트리가 새로 지어졌으면(핫 리로드) 고른 위젯 · 포인터 · 포커스를 새 트리로 이어 갑니다. 고친 값이 있었으면(@p bDirty) 버렸다고 알립니다. */
        void syncTree( UIScreen& screen, bool bDirty );
        /** @brief 화면을 닫고 문화권 사본과 감시 값을 놓습니다(패널 종료). */
        void shutdown();
        /** @brief 지금 미리보기 화면입니다. 없으면 nullptr 입니다. */
        UIScreen* findPreviewScreen() const;
        /** @brief 미리보기 렌더 텍스처(`_targetPath`)의 RHI 핸들입니다. 아직 없거나 GPU 에 올라가지 않았으면 0 입니다. */
        RHITextureHandle findTargetTexture() const;
        /** @brief 툴바 테마 콤보에 올릴 테마 이름을 목록 순서로 @p outListName 에 채웁니다(비우고 채운다). 테마 서비스는 Model 안에서만 찾는다. */
        static void collectThemeNames( vector<hashed_string>& outListName );
        /** @brief 마지막으로 열지 못한 까닭입니다. 비면 오류가 없다. */
        const string& getError() const { return _error; }

        // --- 저장 · 되돌리기 ---------------------------------------------------------------
        /** @brief 입력 흉내나 애니메이션이 트리 값을 바꾸지 않았고 문서가 열려 있으면 true 입니다. */
        bool canSaveDocument() const;
        /** @brief 미리보기 트리를 `UIDocumentWriter` 로 문서 파일에 씁니다. 핫 리로드가 다시 읽기를 기다립니다. */
        [[nodiscard]] bool saveDocument( AssetWriter& writer );

        // --- 보기 설정 ---------------------------------------------------------------
        /** @brief 고른 해상도 견본입니다. 테이블을 처음 쓸 때 읽고, 읽지 못했으면 nullptr 입니다. */
        const UIResolutionPreset*      loadSelectedResolution();
        const UIResolutionPresetTable& getResolutionTable() const { return _viewParams.getResolutionTable(); }
        uint32                         getResolutionIndex() const { return _viewParams.getResolutionIndex(); }
        void                           setResolutionIndex( uint32 index ) { _viewParams.setResolutionIndex( index ); }
        const hashed_string&           getTheme() const { return _viewParams.getTheme(); }
        void                           setTheme( const hashed_string& theme ) { _viewParams.setTheme( theme ); }
        /** @brief 언어 콤보의 코드 목록입니다(첫 줄 = 게임 언어). */
        const vector<string>& getLanguageChoices() const { return _listLanguage; }
        /** @brief 고른 언어 코드입니다. 비면 게임 언어 그대로입니다. */
        const string& getLanguage() const { return _language; }
        /** @brief 언어 콤보의 @p index 번째 줄을 고릅니다. */
        void     selectLanguage( uint32 index );
        float32& editUIScale() { return _viewParams.editUIScale(); }
        float32& editTextScale() { return _viewParams.editTextScale(); }
        float32& editSafeZone() { return _viewParams.editSafeZone(); }
        /** @brief 견본을 가로로 돌려 볼지입니다(`UIPreviewLogic::rotatePreset`). */
        uint8&            getMutableRotated() { return _viewParams.getMutableRotated(); }
        const UIViewport& getViewport() const { return _viewport; }

        // --- 고른 위젯 · 위젯 목록 ---------------------------------------------------------------
        WidgetID         getSelected() const { return _selected; }
        optional<uint32> getSelectedOrdinal() const { return _selectedOrdinal; }
        /** @brief 위젯 @p widget(문서 순서 번호 @p ordinal)을 고릅니다. */
        void select( WidgetID widget, uint32 ordinal );
        /** @brief UI 점 @p point 아래의 맨 위 위젯을 고릅니다(없으면 고름을 비운다). */
        void selectAt( const WidgetTree& tree, const float2& point );
        /** @brief 위젯 목록 행입니다. 트리나 그 구조 세대가 바뀔 때만 다시 짓는다. */
        const vector<UIPreviewWidgetRow>& updateWidgetRows( const WidgetTree& tree );

        // --- 프로퍼티 편집 ---------------------------------------------------------------
        /** @brief 고른 위젯 @p widget 의 프로퍼티 기준 값이 그 위젯 것이 아니면 다시 잡습니다 — 그리드가 값을 바꿨을 때 이전 값을 알기 위해서입니다. */
        void syncBaseline( const Widget& widget );
        /**
         * @brief 그리드가 고른 위젯의 프로퍼티 하나를 고쳤다고 알립니다. 값은 이미 바뀌었고, 되돌리기는 상호작용 구간으로 쥔다 — 구간이 끝나면(`finishPropertyInteraction`)
         *        (구간 전 값, 끝 값)을 한 항목으로 남긴다(감사 P0-1, 언리얼 `FScopedTransaction` 을 누를 때 열고 뗄 때 닫는 자리).
         */
        void onPropertyEdited( const PropertyInfo& prop );
        /** @brief 상호작용 구간이 끝났습니다(활성 위젯이 없다 — View 가 판단한다). 쥔 프로퍼티 편집이 있으면 되돌리기 항목 하나로 남깁니다. */
        void finishPropertyInteraction();
        /**
         * @brief 슬롯 편집 하나(손잡이 · Slot 필드 · 격자 셀)를 맺습니다 — `_slot` 텍스트 전후가 다르면 되돌리기 항목을 남기고 dirty 로 하고 기준 값을 다시 잡게 합니다.
         * @return 항목을 남겼으면 true 입니다.
         */
        bool commitSlotEdit( optional<uint32> ordinal, const string& oldText, const string& newText );

        // --- 디자이너: 팔레트 · 구조 편집 ---------------------------------------------------------------
        /**
         * @brief 팔레트(위젯 타입 목록)를 처음이거나 타입 표가 바뀌었으면(`TypeRegistry::getGeneration`) 다시 모읍니다.
         * @details 게임 모듈이 내려가면 목록의 타입 포인터가 끊긴다 — 프레임 간격으로 모으면 그 사이에 끊긴 포인터를 읽는다.
         */
        void                           refreshPalette();
        const vector<const TypeInfo*>& getPaletteTypes() const { return _listPaletteType; }
        const hashed_string&           getPaletteType() const { return _paletteType; }
        void                           setPaletteType( const hashed_string& typeName ) { _paletteType = typeName; }
        /** @brief 위젯 타입 @p typeName 을 @p pTarget 에 붙이고(패널이면 그 안에, 아니면 그 뒤에) 되돌리기 항목을 남깁니다. 붙였으면 true 입니다. */
        bool addWidget( UIScreen& screen, const hashed_string& typeName, Widget* pTarget );
        /**
         * @brief 위젯 타입 @p typeName 을 @p pTarget 에 붙일 수 있으면 true 입니다(`addWidget` 이 실패하는 두 까닭(모르는 타입 · 받을 패널 없음)을 미리 본다). 트리를 바꾸지 않는다.
         * @details 팔레트 끌기가 놓을 자리를 열기 전에 부른다(EditorUI R11) — 붙지 않을 자리는 강조하지 않고 끄는 쪽이 금지 표시를 한다.
         */
        [[nodiscard]] bool canAddWidget( WidgetTree& tree, const hashed_string& typeName, Widget* pTarget ) const;
        /** @brief 고른 위젯을 지울 수 있으면 true 입니다(루트가 아니다). */
        bool canDeleteSelected( const WidgetTree& tree ) const;
        /** @brief 고른 위젯을 트리에서 분리해 되돌리기 항목에 맡깁니다. 루트는 지우지 않습니다. 지웠으면 true 입니다. */
        [[nodiscard]] bool deleteSelected( UIScreen& screen );
        /** @brief 고른 위젯을 형제 사이에서 @p delta 칸 옮길 수 있으면 true 입니다. */
        bool canMoveSelected( const WidgetTree& tree, int32 delta ) const;
        /** @brief 고른 위젯을 형제 사이에서 @p delta 칸 옮기고 되돌리기 항목을 남깁니다. */
        void moveSelected( WidgetTree& tree, int32 delta );
        /** @brief 옮기기 손잡이를 점 @p point(화면 UI 단위)에 놓았습니다 — 부모가 상자면 자식 순서를, 격자면 행 · 열을 바꾸고 되돌리기 항목 하나를 남깁니다. */
        void dropLayoutHandle( WidgetTree& tree, Widget& widget, const float2& point );

        // --- 입력 흉내 ---------------------------------------------------------------
        bool isInteracting() const { return _bInteract; }
        /** @brief 입력 흉내를 켜거나 끕니다. 탐색 방식을 끄고, 끄면 호버를 비웁니다. */
        void setInteracting( bool bInteract );
        /** @brief 탐색 방향(`UINavigationDirection` 값)으로 포커스를 옮깁니다. 포커스가 없으면 첫 포커스 위젯을 잡습니다. 옮겼으면 true 입니다. */
        bool navigateFocus( UIScreen& screen, uint32 direction );
        /** @brief 포커스 위젯 가운데를 누른 것처럼 포인터 이벤트를 보냅니다(확인 입력 흉내). */
        void acceptFocus( UIScreen& screen );
        /** @brief 입력 흉내 한 프레임을 미리보기 트리에 넣습니다(호버 · 누름 · 뗌 · 휠). */
        void feedPointer( UIScreen& screen, const UIPreviewPointerInput& input );

        // --- 애니메이션 ---------------------------------------------------------------
        /** @brief 고른 애니메이션입니다. 화면 재생기에 없으면 첫 애니메이션으로 고칩니다. 애니메이션이 없으면 빈 이름입니다. */
        const hashed_string& syncAnimation( const UIAnimationPlayer& player ) { return _animation.sync( player ); }
        void                 chooseAnimation( UIAnimationPlayer& player, const hashed_string& name ) { _animation.choose( player, name ); }
        void                 playAnimation( UIAnimationPlayer& player );
        bool                 isAnimationPaused() const { return _animation.isPaused(); }
        /** @brief 고른 애니메이션이 재생기에 떠 있으면 true 입니다(멈춤 단추는 이때만 뜻이 있다). */
        bool isAnimationActive( const UIAnimationPlayer& player ) const { return _animation.isActive( player ); }
        /** @brief 떠 있는 애니메이션을 멈추거나 잇습니다. 떠 있지 않으면 아무것도 하지 않습니다. */
        void   togglePauseAnimation( UIAnimationPlayer& player ) { _animation.togglePause( player ); }
        void   stopAnimation( UIAnimationPlayer& player ) { _animation.stop( player ); }
        uint8& editAnimationLoop() { return _animation.editLoop(); }
        /** @brief 시간 막대에 보일 시각과 길이입니다. 재생 중이면 지금 시각을 따라가고 true 입니다. */
        bool readAnimationTime( const UIAnimationPlayer& player, float32& outTime, float32& outDuration ) { return _animation.readTime( player, outTime, outDuration ); }
        /** @brief 시간 막대를 끌었습니다 — 그 시각에서 멈춘 채 값을 보입니다(이벤트는 보내지 않는다). */
        void scrubAnimation( UIAnimationPlayer& player, float32 seconds );

        // --- 감시 값 ---------------------------------------------------------------
        /** @brief 이번 프레임의 감시 값을 모읍니다. 화면이 없으면 비웁니다. */
        void               updateWatchValues( const UIScreen* pScreen, bool bDirty, bool bTextureReady );
        void               resetWatchValues() { _watchValues = WatchValues{}; }
        const WatchValues& getWatchValues() const { return _watchValues; }

    private:
        /** @brief 에디터 범위의 UI 시스템입니다. 없으면 nullptr 입니다. Model 안에서만 쓴다. */
        static UISubsystem* findUISystem();
        /** @brief UI 테마 서비스입니다. 없으면 멈춘다. */
        static UIThemeSubsystem& getThemeController();
        /** @brief 화면 밖 UI 화면(미리보기가 그리는 자리)입니다. 없으면 멈춘다. */
        static UIOffscreenScreensSubsystem& getOffscreenScreens();
        /** @brief 미리보기 화면을 닫습니다(포인터 · 포커스를 놓고 되돌리기 세대를 올린다). */
        void closePreview();
        /** @brief 문서 순서 번호 @p parentOrdinal 인 상자 패널의 @p fromIndex 번째 자식을 @p toIndex 번째로 옮기고 되돌리기 항목을 남깁니다. */
        void reorderChild( uint32 parentOrdinal, uint32 fromIndex, uint32 toIndex );

    private:
        /** @brief 분리한 위젯을 되돌리기 항목이 가지고 있는 상자입니다(지우기를 되돌리면 같은 위젯을 다시 끼운다). */
        struct RemovedWidget;

        /** @brief 프로퍼티 하나의 기준 값입니다. */
        struct BaselineValue
        {
            string _name{};
            string _text{};
        };
        /** @brief 쥔 상호작용 구간 하나입니다 — 구간 전 값과 지금 값. 세대가 다르면 그 트리의 항목이다(새 트리에 쓰지 않는다). */
        struct PendingPropertyEdit
        {
            string _name{};
            string _oldText{};
            string _newText{};
            uint32 _ordinal{ 0 };
            uint32 _generation{ 0 };
        };

        /**
         * @class ViewParams
         * @brief 미리보기를 어떤 화면으로 볼지입니다(해상도 견본 · 돌리기 · 배율 · 안전 영역 · 테마). 문서를 바꾸거나 화면을 닫아도 남는다.
         */
        class ViewParams
        {
        public:
            ViewParams();

            /** @brief 해상도 견본 표 @p tableID 를 한 번 읽고 기본 견본을 고릅니다. 이미 읽어 봤으면(실패도) 아무것도 하지 않습니다. 워커가 사본에 부르기도 한다. */
            void loadResolutionTable( const AssetID& tableID );
            /** @brief 표를 읽어 봤으면(실패 포함) true 입니다. */
            bool isResolutionTableAttempted() const { return _bResolutionTableAttempted == SW_TRUE; }
            /** @brief 고른 해상도 견본입니다. 표를 읽지 못했으면 nullptr 입니다. */
            const UIResolutionPreset* findResolution() const;
            /** @brief 배율 규칙 @p scaleRule 와 견본 @p resolution 으로 이 설정의 뷰포트를 만듭니다. */
            UIViewport makeViewport( const UIScaleSettings& scaleRule, const UIResolutionPreset& resolution ) const;

            const UIResolutionPresetTable& getResolutionTable() const { return _resolutionTable; }
            uint32                         getResolutionIndex() const { return _resolutionIndex; }
            void                           setResolutionIndex( uint32 index ) { _resolutionIndex = index; }
            const hashed_string&           getTheme() const { return _theme; }
            void                           setTheme( const hashed_string& theme ) { _theme = theme; }
            float32                        getTextScale() const { return _textScale; }
            float32&                       editUIScale() { return _uiScale; }
            float32&                       editTextScale() { return _textScale; }
            float32&                       editSafeZone() { return _safeZone; }
            uint8&                         getMutableRotated() { return _bRotated; }

        private:
            UIResolutionPresetTable _resolutionTable; ///< 해상도 견본 — 처음 쓸 때 한 번 읽는다
            hashed_string           _theme;           ///< 빈 이름 = 게임의 지금 테마
            uint32                  _resolutionIndex;
            float32                 _uiScale;
            float32                 _textScale;
            float32                 _safeZone;
            uint8                   _bRotated;
            uint8                   _bResolutionTableAttempted : 1; ///< 테이블을 읽어 봤다(실패도 한 번만 알린다)
        };

        /**
         * @class AnimationPlayback
         * @brief 고른 애니메이션과 재생 조작입니다. 재생기는 화면의 것이라 부를 때마다 받는다.
         */
        class AnimationPlayback
        {
        public:
            AnimationPlayback();

            bool   isPaused() const { return _bPaused; }
            uint8& editLoop() { return _bLoop; }
            /** @brief 재생기가 화면과 함께 새것이 됐습니다 — 멈춤 표시와 시각을 되돌린다. 고른 애니메이션 · 반복은 남는다. */
            void resetPlayback();
            /** @brief 고른 애니메이션이 재생기에 없으면 첫 애니메이션으로 고칩니다. */
            const hashed_string& sync( const UIAnimationPlayer& player );
            void                 choose( UIAnimationPlayer& player, const hashed_string& name );
            void                 play( UIAnimationPlayer& player );
            void                 togglePause( UIAnimationPlayer& player );
            void                 stop( UIAnimationPlayer& player );
            void                 scrub( UIAnimationPlayer& player, float32 seconds );
            bool                 isActive( const UIAnimationPlayer& player ) const;
            /** @brief 고른 애니메이션이 떠 있으면 지금 시각과 길이를 채우고 true 입니다. */
            bool tryGetPlaybackTime( const UIAnimationPlayer& player, float32& outTime, float32& outDuration ) const;
            /** @brief 시간 막대에 보일 시각과 길이입니다. 재생 중이면 지금 시각을 따라가고 true 입니다. */
            bool readTime( const UIAnimationPlayer& player, float32& outTime, float32& outDuration );

        private:
            hashed_string _name;      ///< 고른 애니메이션(빈 이름 = 없음)
            Duration      _scrubTime; ///< 시간 막대 값
            uint8         _bLoop;
            uint8         _bPaused : 1;
        };

        /** @brief 워커에 넘기는 읽을 문서입니다. 서비스에서 찾을 것은 게임 스레드가 채운다. */
        struct ReadRequest
        {
            string                    _path{};
            vector<string>            _listThemeSheet{};      ///< 고른 테마의 스타일 시트
            AssetID                   _resolutionTable{};     ///< 해상도 견본 표(에디터 기본 에셋)
            UIScaleSettings           _uiScale{};             ///< 게임의 UI 배율 규칙 — 화면 태그를 정한다
            ViewParams                _viewParams{};          ///< 지금 보기 설정
            UIDocumentCacheSubsystem* _pDocuments{ nullptr }; ///< 엔진 범위라 에디터 잡보다 오래 산다(에디터 종료가 잡을 기다린다)
        };
        /** @brief 워커가 읽어 둔 것입니다. 문서와 시트는 캐시에 있고 여기에는 해상도 견본 표가 든 보기 설정만 온다. */
        struct PreparedRead
        {
            string     _path{};
            ViewParams _viewParams{};
        };

        using ReadJob = EditorDocumentReadJob<ReadRequest, PreparedRead>;

        /** @brief 워커 본문(`EditorDocumentReadJob::prepare`)입니다. 미리보기가 지을 화면 태그 변형으로 문서 연쇄와 시트를 캐시에 읽는다. */
        static optional<PreparedRead> readInBackground( const ReadRequest& request, const StopToken& stopToken );
        /** @brief 해상도 견본 표의 에셋입니다(에디터 기본 에셋 표가 원본이다). */
        static AssetID getResolutionTableID();
        void           setDirty( bool bDirty );
        void           notifyTargetReleasing();
        /** @brief 입력 흉내나 애니메이션이 트리 값을 바꿨음을 기록합니다(저장을 막고 Reload 로 되찾게 합니다). */
        void markPreviewMutated() { _bMutated = SW_TRUE; }
        void setNavigationMode( bool bNavigation );
        void captureBaseline( const Widget& widget );
        /** @brief 프로퍼티 편집 하나를 되돌리기 항목으로 남깁니다(인스펙터와 슬롯 편집이 함께 씁니다). */
        void pushPropertyEdit( const PendingPropertyEdit& edit );
        /** @brief 되돌리기 항목이 만든 세대 @p generation 이 지금 세대일 때만 미리보기 화면을 돌려줍니다(다시 지은 트리에 옛 항목이 쓰지 않게). */
        UIScreen* findScreenOfGeneration( uint32 generation ) const;
        /** @brief 지금 기준 값 목록에서 @p propertyName 의 글을 @p text 로 바꿉니다. */
        void setBaselineText( const string& propertyName, const string& text );
        /** @brief 이름으로 위젯 형식을 찾습니다(형식 등록부가 없으면 nullptr). */
        static const TypeInfo* findWidgetType( const hashed_string& typeName );
        /** @brief 구조를 고친 뒤 고름 · 기준 값 · 호버를 정리합니다 — @p selectedOrdinal 의 위젯을 고릅니다(비어 있으면 고름을 푼다). */
        void afterStructureEdit( UIScreen& screen, optional<uint32> selectedOrdinal );
        /** @brief 되돌리기와 다시 하기가 부릅니다 — 문서 순서 번호 @p ordinal 의 위젯 프로퍼티 @p propertyName 에 @p text 를 씁니다. 다른 세대의 항목이면 버립니다. */
        void applyEditedText( uint32 generation, uint32 ordinal, const string& propertyName, const string& text );
        /** @brief 문서 순서 번호 @p parentOrdinal 인 패널의 @p index 번째에 @p typeName 위젯을 끼웁니다. 다른 세대의 항목이면 버립니다. */
        void applyInsert( uint32 generation, const hashed_string& typeName, uint32 parentOrdinal, uint32 index );
        /** @brief 그 위치의 위젯을 분리합니다. @p pHolder 가 있으면 분리한 위젯을 맡깁니다(지우기를 다시 하기). 없으면 버립니다(추가를 되돌리기). */
        void applyDetach( uint32 generation, uint32 parentOrdinal, uint32 index, const shared_ptr<RemovedWidget>& pHolder );
        /** @brief @p pHolder 가 가진 위젯을 그 위치에 다시 끼웁니다(지우기를 되돌리기). */
        void applyReattach( uint32 generation, uint32 parentOrdinal, uint32 index, const shared_ptr<RemovedWidget>& pHolder );
        /** @brief 패널 @p parentOrdinal 의 @p fromIndex 번째 자식을 @p toIndex 번째로 옮깁니다. 다른 세대의 항목이면 버립니다. 옮겼으면 true 입니다. */
        bool applyMove( uint32 generation, uint32 parentOrdinal, uint32 fromIndex, uint32 toIndex );

    private:
        unique_ptr<UndoRecorder>          _pUndoRecorder;       ///< 패널 문서의 스택에 되돌리기를 올린다(모델이 사라지면 그 명령이 빠진다). 포인터라 헤더가 되돌리기 배관을 끌지 않는다(MVVM View include 계약)
        Delegate<void( bool )>            _onDirtyChanged;      ///< 문서 dirty 를 패널에 알린다
        Delegate<void()>                  _onTargetReleasing;   ///< 렌더 텍스처를 놓기 직전에 뷰에 알린다
        vector<UIPreviewWidgetRow>        _listRow;             ///< 위젯 목록 행. 트리나 그 구조 세대가 바뀔 때만 다시 짓는다
        const WidgetTree*                 _pRowTree;            ///< `_listRow` 를 지은 트리
        uint64                            _rowTreeGeneration;   ///< `_listRow` 를 지은 때의 `WidgetTree::getStructureGeneration`(세대는 1 부터)
        vector<string>                    _listLanguage;        ///< 언어 콤보의 코드(첫 줄 = 게임 언어)
        vector<BaselineValue>             _listBaseline;        ///< 고른 위젯의 프로퍼티 기준 값
        optional<PendingPropertyEdit>     _pendingPropertyEdit; ///< 쥔 상호작용 구간(그리드 끌기 · 글 칸). 끝나면 되돌리기 항목 하나가 된다
        vector<const TypeInfo*>           _listPaletteType;     ///< 팔레트의 위젯 타입(이름순)
        hashed_string                     _paletteType;         ///< 팔레트에서 고른 타입(Add 가 붙인다)
        string                            _openedDocument;      ///< 지금 미리보기 화면의 문서
        string                            _targetPath;          ///< 지금 렌더 텍스처 경로
        string                            _nextTargetPath;      ///< `syncPreview` 가 프레임마다 다시 쓰는 크기 맞춘 경로(칸을 다시 써 프레임 할당이 없다)
        vector<Widget*>                   _listWatchWidget;     ///< `updateWatchValues` 가 프레임마다 다시 채우는 문서 순서 위젯 목록
        string                            _error;               ///< 마지막으로 열지 못한 까닭
        string                            _language;            ///< 고른 언어 코드. 빈 값 = 게임 언어 그대로
        ViewParams                        _viewParams;
        ReadJob                           _readJob; ///< 창의 첫 프레임이 파일을 기다리지 않게 하는 미리 읽기(`prepareRead`)
        AnimationPlayback                 _animation;
        UIPointerState                    _pointer; ///< 입력 흉내의 포인터 상태(미리보기 트리 하나만 본다)
        UIViewport                        _viewport;
        UIPreviewPointerTracker           _pointerTracker; ///< 입력 흉내의 포인터 판단(누른 버튼 · 안에 있음 · 마지막 위치)
        UIFocusManager                    _focus;          ///< 입력 흉내의 포커스(탐색 방향)
        unique_ptr<LocalizationSubsystem> _pLocalization;  ///< 이 미리보기의 문화권 관리자 사본(언어를 골랐을 때만)
        WatchValues                       _watchValues;
        UIScreenHandle                    _screen;
        WidgetID                          _selected;
        WidgetID                          _seenRootID;       ///< 마지막으로 본 트리 루트(바뀌면 문서를 다시 읽은 것)
        WidgetID                          _baselineWidget;   ///< 기준 값을 잡은 위젯
        optional<uint32>                  _selectedOrdinal;  ///< 고른 위젯의 문서 순서 번호(트리를 새로 지어도 이어 간다). 고르지 않았으면 비어 있다.
        uint32                            _generation;       ///< 트리가 새로 지어질 때마다 오른다(옛 되돌리기 항목을 끊는다)
        uint32                            _gameTextRevision; ///< 사본을 만들 때 본 게임 텍스트 버전
        uint32                            _languageIndex;
        uint32                            _paletteGeneration;      ///< 팔레트를 모은 때의 타입 표 세대(`TypeRegistry::getGeneration`)
        uint32                            _slotEditCount;          ///< 적용된 슬롯 편집 수(감시 값)
        uint8                             _bInteract          : 1; ///< 입력 흉내를 켰는지(이미지 위 클릭이 선택 대신 UI 로 간다)
        uint8                             _bNavigationMode    : 1; ///< 탐색 방식으로 보이는지(포커스 테두리)
        uint8                             _bMutated           : 1; ///< 입력 흉내나 애니메이션이 트리 값을 바꿨는지
        uint8                             _bApplyLocalization : 1; ///< 화면에 문화권 관리자를 다시 등록해야 하는지(화면을 새로 열었거나 언어를 바꿨다)
        uint8                             _bAwaitReload       : 1; ///< 저장했고 핫 리로드가 트리를 다시 만들기를 기다리는지
        bool                              _bReloadedAfterSave;     ///< 그 뒤 트리가 새로 지어졌는지(감시 값) NOLINT(sw-bool-flag): 집합체다(중괄호 · 지정 초기화로 만든다) — C++17 비트필드는 기본값을 둘 수 없어 `T x;` 가 값을 남기지 않는다
    };
} // namespace sw::editor
