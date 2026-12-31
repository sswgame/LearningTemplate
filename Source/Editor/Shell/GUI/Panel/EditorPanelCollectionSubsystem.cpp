#include "pch.h"

#include "Editor/Shell/GUI/Panel/EditorPanelCollectionSubsystem.h"

#include "Core/Algorithm/VectorUtil.h"
#include "Core/Base/Constants.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/File/FileUtil.h"
#include "Core/File/ProcessRoots.h"
#include "Core/GlobalVariable/GlobalVariableManager.h"
#include "Core/Log/FatalFormat.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/StringUtil.h"
#include "Core/Time/MonotonicClock.h"

#include "Dev/Tools/Automation/Interface/AutomationWatchRegistration.h"
#include "Dev/Tools/Console/Interface/DevCommandRegistrySubsystem.h"

#include "Editor/Base/Commands/Asset/EditorDocumentAutosaveWriteJob.h"
#include "Editor/Base/Commands/Scene/EditorAutosaveSubsystem.h"
#include "Editor/Base/Config/EditorPaths.h"
#include "Editor/Base/Config/EditorToolDefaults.h"
#include "Editor/Base/EditorSubsystemRegistration.h"
#include "Editor/Base/ScopedEditorProfile.h"
#include "Editor/Base/Workspace/Asset/EditorAssetType.h"
#include "Editor/Base/Workspace/EditorSubsystems.h"
#include "Editor/Base/Workspace/Layout/EditorPanelID.h"
#include "Editor/Base/Workspace/Layout/EditorPanelRequestSubsystem.h"
#include "Editor/Shell/GUI/EditorChrome.h"
#include "Editor/Shell/GUI/Panel/EditorDockLayout.h"
#include "Editor/Shell/GUI/Panel/EditorDocumentPanelBase.h"
#include "Editor/Shell/GUI/Panel/EditorPanel.h"
#include "Editor/Shell/GUI/Panel/Model/EditorPanelTitles.h"
#include "Editor/Shell/GUI/Panel/Model/EditorWatchUtil.h"

#include "Engine/Data/Content/AssetPaths.h"
#include "Engine/Data/Content/ContentHash.h"
#include "Engine/Diagnostics/Profiling/FrameProfilerSubsystem.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

// 문서 패널 자동 저장의 주기입니다 — 열린 문서 패널의 사본(`EditorDocumentPanelBase::takeAutosaveCopies`)을 주기마다 모아 워커로 씁니다(감사 E-1). ImGui 를 그리지 않는다.
namespace sw::editor
{
    /**
     * @class EditorDocumentAutosaveScheduler
     * @brief 주기(`EditorToolDefaults::_documentAutosave` — 설정 필수)가 지나면 dirty 문서의 사본을 모아 쓰기 잡(`EditorDocumentAutosaveWriteJob`)에 넘깁니다.
     * @details 상호작용 구간 중인 문서(`DocumentAutosaveResult::Deferred`)는 이 판에서 빼고 주기를 다시 재지 않는다 — 구간이 끝난 첫 프레임에 그 문서만 다시 나온다(다른 문서는 글이 같아 다시 나오지 않는다).
     *          낸 잡이 끝나지 않았으면 내지 않고 다음 프레임에 다시 본다(앞 묶음을 새 세대가 버리지 않게). 사본 폴더는 씬 자동 저장의 세션 폴더다 — 세션이 없으면 쓰지 않는다.
     *          패널 관리자가 들고, 패널을 다 그린 뒤 프레임마다 부른다(UI 스레드만).
     */
    class EditorDocumentAutosaveScheduler
    {
    public:
        /**
         * @brief 패널 목록 @p listPanel(패널 관리자의 줄 그대로) 을 보고 주기가 되었으면 사본을 냅니다.
         * @details 주기가 되지 않은 프레임(거의 모든 프레임)은 목록을 읽지 않고 돌아온다. 부르는 쪽이 프레임마다 패널 포인터 목록을 새로 짓지 않게 하려는 것이다.
         *          쓰기 잡이 끝난 프레임만 예외다. 쓴 사본을 낸 패널에 확정해야 다음 꺼내기가 같은 글을 다시 내지 않는다(`confirmAutosaveCopy`).
         */
        void update( const vector<EditorPanelCollectionSubsystem::Entry>& listPanel );
        /** @brief 다음 판은 주기를 보지 않습니다(`autosave.documentsNow`). */
        void requestNow() { _bForceNext = true; }

        uint32 getWrittenCount() const { return _writtenCount; }

    private:
        /** @brief 워커가 쓴 사본 @p listWritten 을 낸 패널에 확정하고 쓴 수를 셉니다. 그 사이 닫혀 목록에서 빠진 패널은 건너뛴다. */
        void confirmWrittenCopies( const vector<EditorPanelCollectionSubsystem::Entry>& listPanel, const vector<EditorDocumentAutosaveEntry>& listWritten );

    private:
        Stopwatch                      _sinceCopy{};
        EditorDocumentAutosaveWriteJob _writeJob{};
        vector<const EditorPanel*>     _listDeferred{};      ///< 지난 판에 미룬 패널 — 비어 있지 않으면 이 패널만 다시 묻는다(다른 문서의 글을 끄는 동안 프레임마다 만들지 않게). 지금 목록에 있는 것만 쓴다(비교만 한다)
        uint32                         _writtenCount{ 0 };   ///< 워커가 쓴 사본 수(끝난 잡의 결과를 더한다)
        bool                           _bForceNext{ false }; ///< 다음 판은 주기를 보지 않는다
    };

    namespace
    {
        struct EditorPanelCollectionSubsystemInternal
        {
            /** @brief 그 등록 줄로 만든 항목입니다. 없으면 nullptr 입니다. */
            static EditorPanelCollectionSubsystem::Entry* findEntryByRegistration( vector<EditorPanelCollectionSubsystem::Entry>& listPanel, const EditorPanelRegistration* pRegistration )
            {
                return VectorUtil::findIf( listPanel, [&]( EditorPanelCollectionSubsystem::Entry& entry )
                { return entry._pRegistration == pRegistration && entry._pInstance != nullptr; } );
            }

            /** @brief 감시 값이 읽는 칸입니다 — `-gv_editorWatchPanel` 패널의 마지막 그리기 · 모으기 시간과 건너뛴 모으기 수. */
            ENUM()
            enum class PanelTimeField : uint8
            {
                DrawMicroseconds,
                GatherMicroseconds,
                SkippedGatherCount,
            };

            /** @brief 감시 대상 패널(`-gv_editorWatchPanel`)의 칸 @p kField 를 읽습니다. 에디터 · 패널이 없거나 재지 않았으면 값이 없다. */
            template <PanelTimeField kField>
            [[nodiscard]] static bool tryGetWatchedPanel( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const EditorPanelCollectionSubsystem* const pPanels = EditorSubsystem::findInEditorScope<EditorPanelCollectionSubsystem>();
                uint64                                      drawNanos{ 0 };
                uint64                                      gatherNanos{ 0 };
                uint64                                      skippedCount{ 0 };
                if ( pPanels == nullptr || pPanels->tryGetWatchedPanelTimes( drawNanos, gatherNanos, skippedCount ) == false )
                    return false;
                const uint64 nanosPerMicro = static_cast<uint64>( constant::time::kNanosecondsPerMicrosecond );
                if constexpr ( kField == PanelTimeField::DrawMicroseconds )
                    outValue = static_cast<float64>( drawNanos ) / static_cast<float64>( nanosPerMicro );
                else if constexpr ( kField == PanelTimeField::GatherMicroseconds )
                    outValue = static_cast<float64>( gatherNanos ) / static_cast<float64>( nanosPerMicro );
                else
                    outValue = static_cast<float64>( skippedCount );
                return true;
            }

            [[nodiscard]] static bool tryGetPanelCreate( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const EditorPanelCollectionSubsystem* const pPanels = EditorSubsystem::findInEditorScope<EditorPanelCollectionSubsystem>();
                if ( pPanels == nullptr )
                    return false;
                outValue = static_cast<float64>( pPanels->getLastPanelCreateNanoseconds() ) / static_cast<float64>( constant::time::kNanosecondsPerMillisecond );
                return true;
            }

            [[nodiscard]] static bool tryGetPanelsDraw( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const EditorPanelCollectionSubsystem* const pPanels = EditorSubsystem::findInEditorScope<EditorPanelCollectionSubsystem>();
                if ( pPanels == nullptr || gv_editorWatchPanel.get().empty() )
                    return false;
                outValue = static_cast<float64>( pPanels->getLastPanelsDrawNanoseconds() ) / static_cast<float64>( constant::time::kNanosecondsPerMicrosecond );
                return true;
            }

            [[nodiscard]] static bool tryGetCopyCount( const GameObjectManager* /*pManager*/, float64& outValue )
            {
                const EditorPanelCollectionSubsystem* const pPanels = EditorSubsystem::findInEditorScope<EditorPanelCollectionSubsystem>();
                if ( pPanels == nullptr )
                    return false;
                outValue = static_cast<float64>( pPanels->getDocumentAutosave().getWrittenCount() );
                return true;
            }

            static DevCommandResult runNow( const vector<string>& /*arguments*/ )
            {
                EditorSubsystem::getInEditorScope<EditorPanelCollectionSubsystem>().getDocumentAutosave().requestNow();
                return DevCommandReply::ok( "the next frame writes the autosave copies of the dirty documents (ignores the interval)" );
            }
        };
    } // namespace

    // `-gv_editorPanelTimes=N` — N 프레임 동안 패널마다 그리기 시간을 모아 한 번 찍는다(평균 · 최대 us, 큰 순). 프로파일러 구간 `GT.Editor.panel.<id>` 와 달리 gather 몫과 최대를 함께 찍는다.
    SW_TEST_GLOBAL_VARIABLE( int32, gv_editorPanelTimes, 0, "N 프레임 동안 에디터 패널마다 그리기 시간을 모아 한 번 로그로 찍는다 (0=끄기)" );

    EditorPanelCollectionSubsystem::EditorPanelCollectionSubsystem()
        : _listPanel{}
        , _listRememberedOpenID{}
        , _pTitleCache{ make_unique<EditorPanelTitleCache>() }
        , _pDocumentAutosave{ make_unique<EditorDocumentAutosaveScheduler>() }
        , _syncedGeneration{ kNotSynced }
        , _panelTimeFrameCount{ 0 }
        , _bPanelTimesReported{ SW_FALSE }
    {
    }

    EditorPanelCollectionSubsystem::~EditorPanelCollectionSubsystem() = default;

    span<const utf8* const> EditorPanelCollectionSubsystem::getSubsystemDependencies() const
    {
        static constexpr const utf8* kArrDependency[] = { EditorPanelRequestSubsystem::kSubsystemName }; // 패널 열기(`focusPanel`)가 여기에 요청한다
        return kArrDependency;
    }

    void EditorPanelCollectionSubsystem::resetToFreshEditor()
    {
        _pTitleCache       = make_unique<EditorPanelTitleCache>();
        _pDocumentAutosave = make_unique<EditorDocumentAutosaveScheduler>();
        _previewBarRecord  = PreviewBarRecord{};
    }

    EditorPanel* EditorPanelCollectionSubsystem::findPanelByID( string_view panelID ) const
    {
        for ( const Entry& entry : _listPanel )
        {
            if ( entry._pInstance == nullptr )
                continue;
            if ( entry._id == panelID || entry._title == panelID )
                return entry._pInstance.get();
        }
        return nullptr;
    }

    EditorPanel* EditorPanelCollectionSubsystem::findDocumentPanel( const EditorAssetType& type ) const
    {
        for ( const Entry& entry : _listPanel )
        {
            if ( entry._pInstance != nullptr && entry._pInstance->getDocumentType() == type )
                return entry._pInstance.get();
        }
        return nullptr;
    }

    EditorPanel* EditorPanelCollectionSubsystem::findPanelForDocument( string_view assetPath ) const
    {
        vector<EditorPanel*> listPanel;
        listPanel.reserve( _listPanel.size() );
        for ( const Entry& entry : _listPanel )
        {
            if ( entry._pInstance != nullptr )
                listPanel.push_back( entry._pInstance.get() );
        }
        return choosePanelForDocument( listPanel, assetPath );
    }

    EditorPanel* EditorPanelCollectionSubsystem::choosePanelForDocument( const vector<EditorPanel*>& listPanel, string_view assetPath )
    {
        EditorPanel* pBest    = nullptr;
        uint32       bestRank = MathUtil::kMaxUInt32;
        for ( EditorPanel* pPanel : listPanel )
        {
            const EditorDocumentPanelBase* pDocument = pPanel->asDocumentPanel();
            if ( pDocument == nullptr || pDocument->isDocumentPathAccepted( assetPath ) == false )
                continue;
            if ( pPanel->isOpen() && pPanel->isWindowFocused() )
                return pPanel;
            // 닫힌 범용 창은 열린 범용 창 모두의 뒤다. 전용 창은 닫혀 있어도 먼저다
            const EditorDocumentScope scope          = pDocument->getDocumentScope();
            const bool                bClosedGeneric = scope != EditorDocumentScope::Dedicated && pPanel->isOpen() == false;
            const uint32              rank           = static_cast<uint32>( scope ) + ( bClosedGeneric ? static_cast<uint32>( EditorDocumentScope::AnyData ) : 0u );
            if ( rank >= bestRank )
                continue;
            pBest    = pPanel;
            bestRank = rank;
        }
        return pBest;
    }

    bool EditorPanelCollectionSubsystem::setPanelOpen( string_view panelID, bool bOpen ) const
    {
        EditorPanel* pPanel = findPanelByID( panelID );
        if ( pPanel != nullptr )
        {
            pPanel->setOpen( bOpen );
            return true;
        }
        return false;
    }

    void EditorPanelCollectionSubsystem::clear()
    {
        _listPanel.clear();
    }

    void EditorPanelCollectionSubsystem::registerDefaultPanels()
    {
        clear();
        _syncedGeneration = kNotSynced;
        syncWithRegistry();
    }

    void EditorPanelCollectionSubsystem::syncWithRegistry()
    {
        using PanelRegistry                         = NamedEntryRegistry<EditorPanelRegistration>;
        const EditorExtensionRegistrationList& list = PanelRegistry::getList();
        if ( list.getGeneration() == _syncedGeneration )
            return;
        _syncedGeneration = list.getGeneration();

        // 1) 등록 목록에서 사라진 줄의 인스턴스를 종료한다(모듈을 내리기 전 — 줄이 빠진 그 자리에서 불린다)
        // 종료하는 동안 목록은 그대로 두고(종료가 패널 목록을 읽는다) 종료한 줄은 표시했다가 한 번에 뺀다.
        vector<uint8> listGone( _listPanel.size(), 0 );
        for ( size_t index = _listPanel.size(); index-- > 0; )
        {
            Entry& entry = _listPanel[index];
            if ( PanelRegistry::find( entry._id ) == entry._pRegistration )
                continue;
            if ( entry._pInstance != nullptr )
            {
                if ( entry._pInstance->hasUnsavedDocument() )
                    SW_LOG_WARNING_ID( "EditorPanelCollectionSubsystem.PanelUnsavedEditsDiscarded", "Panel '%#' had unsaved edits - discarded because its module is unloading", entry._title.c_str() );
                if ( entry._pInstance->isOpen() )
                    _listRememberedOpenID.push_back( entry._id );
                entry._pInstance->shutdown();
            }
            listGone[index] = 1;
        }
        VectorUtil::removeMarked( _listPanel, listGone );
        // 2) 등록 순서대로 다시 줄 세우고 새 줄은 만든다 — 그리기 순서와 Panel 메뉴 순서가 등록 목록과 같다
        vector<Entry> listSorted;
        listSorted.reserve( PanelRegistry::getCount() + _listPanel.size() );
        uint64 createNanos{ 0 };
        uint32 createdCount{ 0 };
        for ( uint32 index = 0; index < PanelRegistry::getCount(); ++index )
        {
            const EditorPanelRegistration& registration = PanelRegistry::getAt( index );
            Entry*                         pExisting    = EditorPanelCollectionSubsystemInternal::findEntryByRegistration( _listPanel, &registration );
            if ( pExisting != nullptr )
            {
                listSorted.push_back( std::move( *pExisting ) );
                continue;
            }
            const Stopwatch         createStopwatch; // 패널 지연 생성의 판정 근거 — 닫힌 패널까지 모두 만드는 비용(감시 값 `Editor.PanelCreateMs`)
            unique_ptr<EditorPanel> pPanel = registration._pCreate();
            createNanos += static_cast<uint64>( createStopwatch.getElapsed().toNanoseconds() );
            if ( pPanel == nullptr )
                continue;
            ++createdCount;
            // 제목은 창 ID 이자 이름 표의 열쇠다. 빈 제목(문서 패널의 애셋 종류 등록에 패널 제목이 없다)과 표에 줄이 없는 제목은 등록 때 멈춘다 —
            // 그리기 전에는 드러나지 않아 그 창을 여는 시나리오만 졌다. 표는 데이터라 컴파일로 막지 못한다(언리얼도 탭 스포너를 등록할 때 이름을 단언한다).
            const utf8* const pTitle = pPanel->getPanelTitle();
            if ( StringUtil::isNullOrEmpty( pTitle ) )
                FatalFormat::reportFatalError( "에디터 패널 '%#' 의 제목이 비었습니다 - 문서 패널이면 그 애셋 종류 등록(SW_EDITOR_ASSET_TYPE)에 패널 제목을 적습니다", registration._pID );
            if ( _pTitleCache->loadRow( pTitle ) == nullptr )
                FatalFormat::reportFatalError( "에디터 패널 '%#' 의 제목 '%#' 이 패널 이름 표에 없습니다 - 표(editor.panels.xml)에 줄을 더합니다", registration._pID, pTitle );
            Entry entry{};
            entry._id             = registration._pID;
            entry._title          = pTitle;
            entry._category       = registration._category;
            entry._pRegistration  = &registration;
            entry._bOpenByDefault = pPanel->isOpen();
            entry._pInstance      = std::move( pPanel );
            if ( VectorUtil::removeSingle( _listRememberedOpenID, entry._id ) != 0 )
                entry._pInstance->setOpen( true );
            listSorted.push_back( std::move( entry ) );
        }
        _listPanel = std::move( listSorted );
        if ( createdCount > 0 )
        {
            _lastPanelCreateNanos = createNanos;
            SW_LOG_INFO_ID( "EditorPanelCollectionSubsystem.PanelsCreated", "Editor panels created: %# in %# us (closed ones included)", createdCount,
                            createNanos / static_cast<uint64>( constant::time::kNanosecondsPerMicrosecond ) );
        }
    }

    uint32 EditorPanelCollectionSubsystem::resetOptionalPanels()
    {
        return resetPanels( false );
    }

    uint32 EditorPanelCollectionSubsystem::resetAllPanels()
    {
        return resetPanels( true );
    }

    uint32 EditorPanelCollectionSubsystem::resetPanels( bool bIncludeCore )
    {
        uint32 resetCount{ 0 };
        for ( Entry& entry : _listPanel )
        {
            const bool bSkippedCore = entry._category == EditorPanelCategory::Core && bIncludeCore == false;
            if ( entry._pInstance == nullptr || bSkippedCore )
                continue;
            // 전부 되돌릴 때(단계 초기화)는 새 프로세스처럼 열린 채 시작하는 도구 패널(Prefab Overrides)도 연다. 도구만 되돌릴 때는 모두 닫는다.
            const bool bOpenAfterReset = bIncludeCore && entry._bOpenByDefault;
            entry._pInstance->shutdown();
            entry._pInstance = entry._pRegistration->_pCreate();
            if ( entry._pInstance != nullptr )
                entry._pInstance->setOpen( bOpenAfterReset );
            ++resetCount;
        }
        return resetCount;
    }

    void EditorPanelCollectionSubsystem::restoreCorePanelVisibility()
    {
        for ( const Entry& entry : _listPanel )
        {
            if ( entry._category == EditorPanelCategory::Core && entry._pInstance != nullptr )
                entry._pInstance->setOpen( entry._bOpenByDefault );
        }
    }

    void EditorPanelCollectionSubsystem::drawOpenPanels()
    {
        const bool bReportTimed = gv_editorPanelTimes > 0 && _bPanelTimesReported == false;
        const bool bWatchTimed  = gv_editorWatchPanel.get().empty() == false;
        const bool bTimed       = bReportTimed || bWatchTimed;
        uint64     panelsDrawNanos{ 0 };
        _idleCounter.beginFrame( EditorChrome::readPanelRefreshInputs() );
        const bool bCanKeepContent = _idleCounter.canKeepContent();
        for ( Entry& entry : _listPanel )
        {
            if ( entry._pInstance == nullptr || entry._pInstance->isOpen() == false )
                continue;
            // 열린 패널만 처음 그릴 때 등록한다 — `GT.Editor.step.panels` 의 패널별 몫이다.
            if ( entry._profileScopeID._slot == FrameProfilerSubsystem::kInvalidSlot )
                entry._profileScopeID = ScopedEditorProfile::registerNamedScope( "GT.Editor.panel.", entry._id.c_str() );
            const ScopedFrameProfile panelProfile{ entry._profileScopeID };
            FrameTimeBudget* const   pRefreshBudget = bCanKeepContent ? &entry._refreshBudget.refillOnce() : nullptr;
            if ( bTimed == false )
            {
                entry._pInstance->draw( pRefreshBudget );
                continue;
            }
            entry._pInstance->setGatherTimed( true );
            const Stopwatch stopwatch;
            entry._pInstance->draw( pRefreshBudget );
            const uint64 elapsedNanos = static_cast<uint64>( stopwatch.getElapsed().toNanoseconds() );
            entry._pInstance->setGatherTimed( false );
            entry._lastDrawNanos   = elapsedNanos;
            entry._lastGatherNanos = entry._pInstance->takeGatherNanoseconds();
            panelsDrawNanos += elapsedNanos;
            if ( bReportTimed )
            {
                entry._drawNanosSum += elapsedNanos;
                entry._gatherNanosSum += entry._lastGatherNanos;
                entry._drawNanosMax = MathUtil::max( entry._drawNanosMax, elapsedNanos );
            }
        }
        if ( bTimed )
            _lastPanelsDrawNanos = panelsDrawNanos;
        if ( bReportTimed && ++_panelTimeFrameCount >= static_cast<uint32>( gv_editorPanelTimes ) )
            reportPanelTimes();
        updateFocusedCommandStack();
        // 그린 뒤에 본다 — 이번 프레임의 편집 · 상호작용 구간이 끝난 상태로 사본을 모은다(감사 E-1)
        _pDocumentAutosave->update( _listPanel );
    }

    void EditorPanelCollectionSubsystem::updateFocusedCommandStack()
    {
        // 패널 id 만 기억한다 — 닫힌 패널 · 사라진 스택은 읽는 순간의 목록에 없어 손으로 풀 것이 없다(`EditorFocusUtil::getFocusedCommandStack`).
        for ( const Entry& entry : _listPanel )
        {
            EditorPanel* const pPanel       = entry._pInstance.get();
            const bool         bFocusedOpen = pPanel != nullptr && pPanel->isOpen() && pPanel->isWindowFocused();
            if ( bFocusedOpen == false )
                continue;
            if ( pPanel->shouldKeepFocusedCommandStack() == false )
                EditorFocusUtil::setFocusedPanel( entry._id );
            return;
        }
    }

    void EditorPanelCollectionSubsystem::reportPanelTimes()
    {
        _bPanelTimesReported = SW_TRUE;
        vector<const Entry*> listEntry;
        for ( const Entry& entry : _listPanel )
        {
            if ( entry._drawNanosSum > 0 )
                listEntry.push_back( &entry );
        }
        VectorUtil::sort( listEntry, []( const Entry* pLeft, const Entry* pRight )
        { return pLeft->_drawNanosSum > pRight->_drawNanosSum; } );
        const uint64 frameCount = MathUtil::max<uint64>( 1u, _panelTimeFrameCount );
        for ( const Entry* pEntry : listEntry )
        {
            SW_LOG_INFO_ID( "EditorPanelCollectionSubsystem.EditorPanelTimeAvgUsMax", "EditorPanelTime|%#|avg %# us|max %# us|gather avg %# us", pEntry->_id.c_str(), pEntry->_drawNanosSum / static_cast<uint64>( constant::time::kNanosecondsPerMicrosecond ) / frameCount,
                            pEntry->_drawNanosMax / static_cast<uint64>( constant::time::kNanosecondsPerMicrosecond ), pEntry->_gatherNanosSum / static_cast<uint64>( constant::time::kNanosecondsPerMicrosecond ) / frameCount );
        }
    }

    bool EditorPanelCollectionSubsystem::tryGetWatchedPanelTimes( uint64& outDrawNanos, uint64& outGatherNanos, uint64& outSkippedGatherCount ) const
    {
        const string watchedID = gv_editorWatchPanel.get();
        for ( const Entry& entry : _listPanel )
        {
            const bool bWatchedOpen = entry._id == watchedID && entry._pInstance != nullptr && entry._pInstance->isOpen();
            if ( bWatchedOpen == false )
                continue;
            outDrawNanos          = entry._lastDrawNanos;
            outGatherNanos        = entry._lastGatherNanos;
            outSkippedGatherCount = entry._pInstance->getSkippedGatherCount();
            return true;
        }
        return false;
    }

    void EditorPanelCollectionSubsystem::shutdownAllPanels()
    {
        for ( const Entry& entry : _listPanel )
        {
            if ( entry._pInstance != nullptr )
                entry._pInstance->shutdown();
        }
    }

    EditorDocumentSaveResult EditorPanelCollectionSubsystem::saveDirtyDocuments( EditorDocumentSaveScope scope )
    {
        const bool               bFocusedOnly = scope == EditorDocumentSaveScope::Focused;
        EditorDocumentSaveResult result       = EditorDocumentSaveResult::NothingToSave;
        for ( const Entry& entry : _listPanel )
        {
            EditorDocumentPanelBase* const pDocument = entry._pInstance != nullptr ? entry._pInstance->asDocumentPanel() : nullptr;
            if ( pDocument == nullptr || pDocument->isDocumentDirty() == false )
                continue;
            const bool bNotFocused = bFocusedOnly && ( entry._pInstance->isOpen() == false || entry._pInstance->isWindowFocused() == false );
            if ( bNotFocused )
                continue;
            if ( pDocument->trySaveDirtyDocument() == false )
            {
                result = EditorDocumentSaveResult::SomeFailed;
                continue;
            }
            if ( bFocusedOnly )
                return EditorDocumentSaveResult::AllSaved; // Ctrl+S 는 포커스 문서 하나를 저장하면 끝난다
            if ( result == EditorDocumentSaveResult::NothingToSave )
                result = EditorDocumentSaveResult::AllSaved;
        }
        return result;
    }

    uint32 EditorPanelCollectionSubsystem::countDirtyDocuments() const
    {
        uint32 count{ 0 };
        for ( const Entry& entry : _listPanel )
        {
            if ( entry._pInstance != nullptr && entry._pInstance->hasUnsavedDocument() )
                ++count;
        }
        return count;
    }

    void EditorPanelCollectionSubsystem::discardAllDirtyDocuments()
    {
        for ( const Entry& entry : _listPanel )
        {
            EditorDocumentPanelBase* const pDocument = entry._pInstance != nullptr ? entry._pInstance->asDocumentPanel() : nullptr;
            if ( pDocument != nullptr )
                pDocument->discardDirtyDocument();
        }
    }

    bool EditorPanelCollectionSubsystem::focusPanel( EditorPanelID panelID )
    {
        if ( findPanelByID( panelID.getView() ) == nullptr )
            return false;
        editor::EditorSubsystem::getSubsystem<EditorPanelRequestSubsystem>().requestOpenPanelByID( panelID.getView() );
        return true;
    }

    bool EditorPanelCollectionSubsystem::maximizePanel( EditorPanelID keepPanelID )
    {
        EditorDockLayout* pDock = editor::EditorSubsystem::findSubsystem<EditorDockLayout>(); // 선택: 셸이 도킹 배치를 알리기 전과 셸 없는 테스트 호스트에는 없다
        if ( pDock == nullptr )
            return false;
        // 직전 배치는 에디터 상태 폴더의 임시 레이아웃으로 둔다(이름 붙인 레이아웃 목록에 섞이지 않게).
        const AbsolutePath folder = EditorPaths::getEditorStateFolder().join( "Temp" );
        if ( pDock->saveNamedLayout( kMaximizeLayoutName, folder ) == false )
            return false;
        vector<string> listCloseID;
        for ( const Entry& entry : _listPanel )
        {
            const bool bPanelToClose = entry._id != keepPanelID.getView() && entry._pInstance != nullptr && entry._pInstance->isOpen();
            if ( bPanelToClose )
                listCloseID.push_back( entry._id );
        }
        for ( const string& panelID : listCloseID )
        {
            (void)setPanelOpen( panelID, false ); // 이미 닫혔으면 할 일이 없다
        }
        (void)focusPanel( keepPanelID ); // 없는 id 면 닫기만 한 것이다
        return true;
    }

    bool EditorPanelCollectionSubsystem::restoreMaximizedLayout()
    {
        EditorDockLayout* pDock = editor::EditorSubsystem::findSubsystem<EditorDockLayout>(); // 선택: 셸이 도킹 배치를 알리기 전과 셸 없는 테스트 호스트에는 없다
        if ( pDock == nullptr )
            return false;
        const AbsolutePath folder = EditorPaths::getEditorStateFolder().join( "Temp" );
        return pDock->requestLoadNamedLayout( kMaximizeLayoutName, folder );
    }

    void EditorPanelCollectionSubsystem::collectOpenDocuments( vector<EditorOpenDocument>& outList ) const
    {
        for ( const Entry& entry : _listPanel )
        {
            const EditorDocumentPanelBase* const pDocument = entry._pInstance != nullptr ? entry._pInstance->asDocumentPanel() : nullptr;
            if ( pDocument == nullptr || pDocument->getDocumentAssetPath().empty() )
                continue;
            const bool bDirty      = pDocument->isDocumentDirty();
            string     unsavedText = bDirty ? pDocument->captureUnsavedText() : string{};
            const bool bFollows    = bDirty == false || unsavedText.empty() == false; // 글이 있어야 새 자리에서 다시 읽은 뒤 편집을 얹는다
            outList.push_back( EditorOpenDocument{ string{ pDocument->getDocumentAssetPath() }, std::move( unsavedText ), bDirty, bFollows } );
        }
    }

    void EditorPanelCollectionSubsystem::collectPanelCommandStacks( uint32& outFocusedWindowID, vector<EditorPanelCommandStack>& outList ) const
    {
        outFocusedWindowID = EditorChrome::findFocusedRootWindowID();
        outList.clear();
        for ( const Entry& entry : _listPanel )
        {
            EditorPanel* const pPanel = entry._pInstance.get();
            if ( pPanel == nullptr || pPanel->isOpen() == false )
                continue;
            outList.push_back( EditorPanelCommandStack{ pPanel->findPanelCommandStack(), pPanel->getWindowID(), pPanel->shouldKeepFocusedCommandStack(), entry._id } );
        }
    }

    // 이 종류의 등록 목록 — EditorModule 이미지에 하나(확장 DLL 의 등록자도 내보낸 이 함수로 오른다).
    SW_DEFINE_REGISTRY( EditorPanelRegistration::getEntries, EditorExtensionRegistrationList, RegistrationOrder::ByOrderThenName )

    SW_AUTOMATION_WATCH( editorPanelDrawUs, "Editor.PanelDrawUs", "Microseconds the panel named by gv_editorWatchPanel took to draw last frame (gather included)",
                         &EditorPanelCollectionSubsystemInternal::tryGetWatchedPanel<EditorPanelCollectionSubsystemInternal::PanelTimeField::DrawMicroseconds>, Simulation );
    SW_AUTOMATION_WATCH( editorPanelGatherUs, "Editor.PanelGatherUs", "Microseconds the panel named by gv_editorWatchPanel spent in gather last frame (0 when it does not gather through gatherViewState)",
                         &EditorPanelCollectionSubsystemInternal::tryGetWatchedPanel<EditorPanelCollectionSubsystemInternal::PanelTimeField::GatherMicroseconds>, Simulation );
    SW_AUTOMATION_WATCH( editorGatherSkipCount, "Editor.GatherSkipCount", "Gathers the panel named by gv_editorWatchPanel skipped because its view model generation did not change",
                         &EditorPanelCollectionSubsystemInternal::tryGetWatchedPanel<EditorPanelCollectionSubsystemInternal::PanelTimeField::SkippedGatherCount>, Simulation );
    SW_AUTOMATION_WATCH( editorPanelCreateMs, "Editor.PanelCreateMs", "Milliseconds the editor spent creating every registered panel (closed ones included) the last time it synced the panel list",
                         &EditorPanelCollectionSubsystemInternal::tryGetPanelCreate, Simulation );
    SW_AUTOMATION_WATCH( editorPanelsDrawUs, "Editor.PanelsDrawUs", "Microseconds every open editor panel took to draw last frame (measured while gv_editorWatchPanel is set)",
                         &EditorPanelCollectionSubsystemInternal::tryGetPanelsDraw, Simulation );

    SW_AUTOMATION_WATCH( editorAutosaveDocumentCopyCount, "Editor.AutosaveDocumentCopyCount", "Document autosave copies the writer finished this session",
                         &EditorPanelCollectionSubsystemInternal::tryGetCopyCount, Simulation );
    SW_DEV_COMMAND( AutosaveDocumentsNow, "autosave.documentsNow", "autosave.documentsNow",
                    "Write autosave copies of the dirty document panels on the next frame (ignores the interval)", &EditorPanelCollectionSubsystemInternal::runNow );

    void EditorDocumentAutosaveScheduler::confirmWrittenCopies( const vector<EditorPanelCollectionSubsystem::Entry>& listPanel, const vector<EditorDocumentAutosaveEntry>& listWritten )
    {
        _writtenCount += static_cast<uint32>( listWritten.size() );
        for ( const EditorDocumentAutosaveEntry& written : listWritten )
        {
            for ( const EditorPanelCollectionSubsystem::Entry& panelEntry : listPanel )
            {
                EditorDocumentPanelBase* const pDocument = panelEntry._pInstance != nullptr ? panelEntry._pInstance->asDocumentPanel() : nullptr;
                if ( pDocument != nullptr && panelEntry._id == written._ownerPanelID )
                    pDocument->confirmAutosaveCopy( written._documentPath, written._textHash );
            }
        }
    }

    void EditorDocumentAutosaveScheduler::update( const vector<EditorPanelCollectionSubsystem::Entry>& listPanel )
    {
        vector<EditorDocumentAutosaveEntry> listWritten;
        const AsyncLoadState                poll = _writeJob.take( listWritten ); // 주기와 무관하게 끝난 결과는 프레임마다 받는다 — 확정이 아래 꺼내기보다 먼저다
        if ( poll == AsyncLoadState::Ready )
            confirmWrittenCopies( listPanel, listWritten );
        if ( _bForceNext == false && _sinceCopy.getElapsed() < editor::EditorSubsystem::getSubsystem<EditorToolDefaults>()._documentAutosave )
            return;
        if ( poll == AsyncLoadState::Pending )
            return; // 앞 묶음이 아직 쓰는 중이다 — 다음 프레임에 다시 본다
        const AbsolutePath& sessionFolder = editor::EditorSubsystem::getSubsystem<EditorAutosaveSubsystem>().getSessionFolder();
        if ( sessionFolder.empty() )
            return; // 씬 자동 저장이 세션을 아직 열지 않았거나 열지 못했다(이유는 거기서 남겼다)

        EditorDocumentAutosaveBatch batch;
        batch._sessionFolder                       = sessionFolder;
        const vector<const EditorPanel*> listRetry = std::move( _listDeferred );
        _listDeferred.clear();
        for ( const EditorPanelCollectionSubsystem::Entry& panelEntry : listPanel )
        {
            EditorPanel* const pPanel = panelEntry._pInstance.get();
            if ( pPanel == nullptr )
                continue;
            EditorDocumentPanelBase* const pDocument = pPanel->asDocumentPanel();
            const bool                     bAsked    = listRetry.empty() || VectorUtil::contains( listRetry, pPanel );
            if ( pDocument == nullptr || bAsked == false )
                continue;
            const size_t                 firstIndex = batch._listEntry.size();
            const DocumentAutosaveResult take       = pDocument->takeAutosaveCopies( batch._listEntry );
            if ( take == DocumentAutosaveResult::Deferred )
                _listDeferred.push_back( pPanel );
            for ( size_t index = firstIndex; index < batch._listEntry.size(); )
            {
                EditorDocumentAutosaveEntry& entry = batch._listEntry[index];
                entry._ownerPanelID                = panelEntry._id;
                if ( pDocument->getDocumentAssetPath().empty() )
                    entry._panelID = panelEntry._id; // 연 에셋이 없는 상태 문서다 — 복원이 이 패널을 연다
                entry._projectRoot                = ProcessRoots::get()._project.str();
                const expected<uint64> sourceHash = EditorAutosaveSubsystem::computeDocumentSourceHash( entry );
                if ( sourceHash.has_value() == false )
                {
                    // 기준 해시가 없는 사본은 복구가 원본과 견줄 수 없다(씬 자동 저장도 이때 쓰지 않는다)
                    SW_LOG_WARNING_ID( "EditorPanelCollectionSubsystem.AutosaveSourceUnreadable", "자동 저장: 원본 '%#' 을 읽지 못해 사본을 쓰지 않았습니다: %#", entry._documentPath, sourceHash.error() );
                    VectorUtil::removeAt( batch._listEntry, index );
                    continue;
                }
                entry._sourceContentHash = *sourceHash;
                ++index;
            }
        }
        // 끄는 중인 문서가 있으면 주기를 다시 재지 않는다 — 구간이 끝난 첫 프레임에 그 문서가 나온다(감사 E-1 "끌기 중이면 한 프레임 미루기")
        if ( _listDeferred.empty() )
        {
            _sinceCopy.restart();
            _bForceNext = false;
        }
        if ( batch._listEntry.empty() )
            return;
        _writeJob.start<&EditorDocumentAutosaveBatch::writeAll>( "EditorDocumentAutosaveWrite", std::move( batch ) );
    }

    SW_EDITOR_SUBSYSTEM( EditorPanelCollectionSubsystem, []( SubsystemCollection& scope )
    {
        EditorPanelCollectionSubsystem& panels = scope.emplaceSubsystem<EditorPanelCollectionSubsystem>();
        (void)scope.expose<IEditorPanelSubsystem>( panels ); // 패널 매니저(GUI)를 모르는 레이어가 인터페이스로 찾는다 — 새 범위라 겹치지 않는다
    } );
} // namespace sw::editor

#include "EditorPanelCollectionSubsystem.cpp.gen.inl"
