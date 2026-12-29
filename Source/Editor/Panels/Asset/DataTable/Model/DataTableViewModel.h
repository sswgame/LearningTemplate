/**
 * @file DataTableViewModel.h
 * @brief 데이터 테이블 창의 모델 — 로컬라이즈 프로젝트 목록 · 고른 프로젝트 · 레코드 표(키 더하기 · 지우기 · 걸러 보기)와 게임 데이터 XML 파일 목록 · 고른 파일의 원문 · 표 문서,
 *        두 문서의 dirty 와 읽기 · 저장 · 되돌리기, 백그라운드 읽기 잡. ImGui 를 모릅니다.
 * @details 패널(`DataTablePanel`)은 툴바 · 표 · 글 상자를 그리고 입력란 글 · 원문 보기 토글 · 표 편집기(`CatalogTableEditor`)만 든다 — 계층 · 인스펙터 `Model/` 과 같은 선이다
 *          (언리얼 데이터 테이블 에디터의 툴킷 상태와 Slate 행 위젯이 나뉜 것과 같다).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Memory/Memory.h"
#include "Core/Path/AbsolutePath.h"

#include "Editor/Base/Commands/Asset/EditorAssetIndexJob.h"
#include "Editor/Base/Commands/Asset/LocalizationSheet.h"
#include "Editor/Base/Workspace/Asset/EditorDocumentModel.h"
#include "Editor/Base/Workspace/Selection/ListSelection.h"
#include "Editor/Base/Workspace/Undo/EditInteraction.h"
#include "Editor/Panels/Asset/Catalog/Model/CatalogDocument.h"

#include "Engine/Base/Module/EditorAPI.h"
#include "Engine/Data/Serialization/Inherit/DataInheritance.h"
#include "Engine/Text/Localization/LocalizationProject.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"
#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class CommandStack;
} // namespace sw

namespace sw::editor
{
    class AssetWriter;

    class DocumentEditRecorder;
    class EditorExternalToolJob;
    class EditorListFilter;
    class EditorStateTextHistory;

    /** @brief 현지화 표에서 어떤 행을 볼지입니다. */
    ENUM()
    enum class LocalizationRowFilter : uint8
    {
        All = 0,   ///< 모든 행
        NeedsWork, ///< 할 일이 남은 행만(`LocalizationRecord::needsWork`) — 언리얼 번역 편집기의 Untranslated · Needs Review 탭 자리
    };

    /** @brief 문화권 하나의 상태별 번역 수입니다. */
    struct LocalizationCultureProgress
    {
        EnumArray<TranslationState, uint32> _arrStateCount{};
    };

    /** @brief 읽은 게임 데이터 파일 하나입니다(`DataTableViewModel::readDocument` 가 채운다). */
    struct DataTableGameDataFile
    {
        DiskPath _diskPath{}; ///< 읽은 파일의 디스크 자리(저장이 쓰는 자리)
        string   _text{};
    };

    /**
     * @class DataTableViewModel
     * @brief 데이터 테이블 창의 상태와 명령입니다. 파일 머리말 참고.
     * @details 두 문서(로컬라이즈 · 게임 데이터)를 한 창이 들기 때문에 dirty 비트가 둘이다. 어느 게임 데이터 파일을 여는지는 패널의 문서 기반(`EditorDocumentPanel`)이 정하고,
     *          모델은 받은 경로의 글만 든다(기반의 `loadDocument`). 콘텐츠 브라우저 · 시나리오가 표를 여는 길도 이 하나다.
     */
    REFLECT( DevReflect )
    class DataTableViewModel final : public EditorDocumentModel<DataTableGameDataFile>
    {
    public:
        REFLECT_BODY( DevReflect );
        /**
         * @param recorder 편집 알림 창구입니다(문서 패널이 쥔다). 게임 데이터 표를 고친 뒤 이리 알려 문서 되돌리기 한 단계가 된다(감사 E-13).
         * @param stack 현지화 레코드 단계가 쌓일 스택입니다(문서 패널의 스택). 한 번의 저장이 두 표를 함께 쓰므로 문서 하나 · 스택 하나다. 모델보다 오래 산다.
         * @param readInteraction `flushRecordEdit` 가 쥔 레코드 편집을 올릴지 정할 때 읽는 위젯 상호작용입니다. 창은 `EditorWidgets::getEditInteraction` 을 건다.
         */
        DataTableViewModel( const DocumentEditRecorder& recorder, CommandStack& stack, Delegate<EditInteraction()> readInteraction );
        ~DataTableViewModel();
        DataTableViewModel( const DataTableViewModel& )            = delete;
        DataTableViewModel& operator=( const DataTableViewModel& ) = delete;

        /** @brief 백그라운드 읽기 잡의 결과를 받고, 아직 읽지 않은 문서는 읽기를 겁니다. 패널이 그리기마다 부릅니다. 현지화 표를 읽기 앞에 @p writer 에 기준을 뜹니다. */
        void pollBackgroundJobs( AssetWriter& writer );

        /**
         * @brief 고친 현지화 표와 열린 게임 데이터 파일을 저장합니다. 둘 다 깨끗해졌으면 true 입니다.
         * @details 현지화 표는 고친 것이 있을 때만 쓴다(실행 중인 게임이 다시 읽는다). 열린 게임 데이터 파일은 dirty 와 무관하게 쓴다 — 언제 저장할지는 문서 패널이 정한다(저장 왕복).
         */
        [[nodiscard]] bool saveDocument( AssetWriter& writer );
        /** @brief `saveDocument` 가 쓸 파일입니다 — 고친 현지화 프로젝트의 표들과 열린 게임 데이터 파일(디스크 경로). */
        void collectFilesToSave( vector<DiskPath>& outListPath ) const;
        /** @brief 고친 현지화 표를 디스크의 내용으로 되돌리고 그 내용을 @p writer 의 기준으로 삼습니다. 게임 데이터 파일은 패널이 다시 엽니다(`loadDocument`). */
        void revertLocalization( AssetWriter& writer );
        bool isLocalizationDirty() const { return _bLocalizationDirty; }
        bool isGameDataDirty() const { return _gameData.isDirty(); }
        bool isAnyDirty() const { return _bLocalizationDirty || _gameData.isDirty(); }

        // ------------------------------------------------------------------------------
        // 로컬라이즈
        // ------------------------------------------------------------------------------
        bool                  isLocalizationLoaded() const { return _bLocalizationLoaded; }
        const vector<string>& getLocalizationProjects() const { return _listLocalizationProject; }
        int32                 getSelectedProjectIndex() const { return _selectedProjectIndex.get(); }
        /** @brief 프로젝트 @p projectIndex 로 바꾸고 다시 읽습니다. 고친 것이 남았으면(잃지 않게) 바꾸지 않습니다. */
        void selectProject( size_t projectIndex );
        // ------------------------------------------------------------------------------
        // 현지화 되돌리기 — 레코드 하나의 전 · 후가 문서 스택의 한 단계다. 프로젝트를 바꾸거나 다시 읽으면 이 기록의 단계를 뺀다.
        // ------------------------------------------------------------------------------
        /** @brief 칸이 활성이 됐습니다. 앞 칸에서 쥔 편집이 있으면 먼저 한 단계로 올리고, 이 레코드의 지금 값을 편집 전 값으로 쥔다(칸을 고치기 전에 부른다). */
        void beginRecordEdit( const LocalizationRecord& record );
        /** @brief 위젯이 풀렸으면 쥔 레코드 편집을 한 단계로 올립니다. 패널이 그리기마다 부릅니다. */
        void flushRecordEdit();

        // ------------------------------------------------------------------------------
        // 현지화 도구 — App 의 헤드리스 작업(`--gather-text` · `--check-text` · `--export-po` · `--import-po`)을 프로세스로 띄운다(소스 트리 전체를 읽어 UI 를 멈춘다).
        // ------------------------------------------------------------------------------
        /** @brief 도구 종류입니다. 헤드리스 진입점(`EditorAPI::runLocalizationTask`)과 같은 네 작업이라 그 열거형을 쓴다. */
        using LocalizationTool = EditorLocalizationTask;
        /** @brief 도구가 끝났을 때 표를 어떻게 할지입니다(`computeReloadResult`). */
        ENUM()
        enum class LocalizationReloadResult : uint8
        {
            Keep,     ///< 도구가 표 파일을 고치지 않았다
            Reload,   ///< 도구가 고친 표 파일을 다시 읽는다
            Conflict, ///< 도구가 표 파일을 고쳤는데 화면 표에도 저장하지 않은 편집이 있다(도는 동안의 되돌리기 · 다시 실행) — 다시 읽지 않고 알린다
        };
        /** @brief 도구를 띄웁니다. 도는 중이거나 저장하지 않은 편집이 있거나 프로젝트가 없으면 false 입니다(도구가 파일을 고쳐 편집과 부딪힌다). @p cultureIndex 는 `ImportPo` 만 본다. */
        bool startLocalizationTool( LocalizationTool tool, size_t cultureIndex );
        /** @brief 도구를 띄울 수 있으면 true 입니다. */
        [[nodiscard]] bool canStartLocalizationTool() const;
        /** @brief 도구가 도는 중이면 true 입니다. 그동안 표는 읽기 전용이다 — 키 더하기 · 지우기 · 저장은 거절하고 창은 표를 끈다(도구가 쓰는 파일과 부딪힌다). */
        [[nodiscard]] bool isLocalizationToolRunning() const;
        /** @brief 마지막 도구의 결과 한 줄입니다. 돌린 적이 없으면 비어 있습니다. */
        const string& getLocalizationToolStatus() const { return _localizationToolStatus; }
        /** @brief 문화권마다 상태별 번역 수를 레코드 한 번 훑어 @p outListProgress 에 채웁니다(머리의 진행도 줄 · 문화권 순). 표가 바뀐 프레임(`getSheetRevision`)에만 부른다. */
        void collectCultureProgress( vector<LocalizationCultureProgress>& outListProgress ) const;

        /** @brief 레코드 표입니다. 칸을 고친 쪽은 `markSourceEdited` · `markTranslationEdited` 를 부릅니다. */
        LocalizationSheet&       editSheet() { return _localizationSheet; }
        const LocalizationSheet& getSheet() const { return _localizationSheet; }
        /**
         * @brief 표의 글 · 상태 · 줄 수가 바뀔 때마다 오르는 판 번호입니다(0 은 쓰지 않는다 — 캐시가 "아직 안 셌다" 로 쓴다).
         * @details 진행도 · 보이는 줄은 표 전체를 훑어 구하니 패널은 이 번호와 검색어가 같은 프레임에 다시 구하지 않는다. `editSheet` 로 글을 고친 쪽은 `mark…` 를 불러 번호를 올린다.
         */
        uint32 getSheetRevision() const { return _sheetRevision; }
        /** @brief 원문을 고친 뒤 부릅니다. 있던 번역은 낡은 것이 됩니다(저장하고 다시 읽은 뒤의 상태와 같게 바로 보인다). */
        void markSourceEdited( LocalizationRecord& record );
        /** @brief 번역 칸을 고친 뒤 부릅니다. 지금 원문의 번역이 되고(저장이 해시를 받고 검토 표시를 걷는다), 비었으면 없음입니다. */
        void markTranslationEdited( LocalizationRecord& record, size_t cultureIndex );
        /** @brief 글을 고치지 않고 낡음 · 검토 표시를 걷습니다. 원문이 바뀌었어도 번역이 그대로 맞을 때입니다. 낡음 · 검토가 아니면 아무 일도 하지 않습니다. */
        void confirmTranslation( LocalizationRecord& record, size_t cultureIndex );
        /**
         * @brief 키 @p key 의 빈 레코드를 더합니다(Add Key 단추). 키가 비었거나 테이블이 없거나 이미 있거나 도구가 도는 중이면 더하지 않습니다.
         * @return 더했으면 true 입니다(입력란을 비운다).
         */
        [[nodiscard]] bool addKey( string_view key );
        /** @brief 레코드 @p recordIndex 를 지우고 그 키를 지운 키로 남깁니다(저장이 테이블에서 뺀다). */
        void deleteRecord( size_t recordIndex );
        /** @brief 필터를 지난 레코드 순번을 모읍니다(@p outListVisibleIndex 는 호출한 쪽이 재사용하는 버퍼). */
        void collectVisibleRecords( const EditorListFilter& filter, vector<size_t>& outListVisibleIndex, LocalizationRowFilter rowFilter = LocalizationRowFilter::All ) const;
        /** @brief 고친 것을 버리고 다음 `pollBackgroundJobs` 가 프로젝트를 다시 읽게 합니다(Reload 단추). 다 읽을 때까지 표는 비어 있어 앞 프로젝트에 키를 더할 수 없습니다. */
        void reloadLocalization();
        /** @brief 고친 것이 있으면 로컬라이즈 프로젝트를 저장합니다. 도구가 도는 중이면 쓰지 않는다. 하나라도 쓰지 못했으면 dirty 를 지우지 않는다 — 저장 확인이 다시 묻는다. */
        void saveLocalization( AssetWriter& writer );

        // ------------------------------------------------------------------------------
        // 게임 데이터 XML
        // ------------------------------------------------------------------------------
        /** @brief 게임 데이터 폴더의 XML 파일 목록입니다(패널 목록). 열린 파일과 상관없다 — 어느 파일을 여는지는 패널의 문서 기반이 정한다. */
        const vector<GameDataFileEntry>& getGameDataFiles() const { return _listGameDataFile; }
        // 게임 데이터 파일 열기 · 다시 읽기는 기반의 `loadDocument( 에셋 id 또는 절대 경로 )` 다. 고친 글은 버린다(바꾸기 전 확인은 문서 패널이 한다).
        // 읽지 못하면 `Invalid` 이고 열린 파일의 경로 · 글이 그대로다. 앞 파일의 글을 새 경로로 옮겨 들면 저장이 앞 내용을 그 파일에 쓴다.
        /** @brief 목록 항목의 디스크 경로 @p absolutePath 를 문서 열기(워크스페이스 포커스)가 받는 에셋 id 로 바꿉니다. 콘텐츠 트리 밖이면 빈 문자열입니다. */
        static string makeGameDataAssetID( const DiskPath& absolutePath );
        /** @brief 열린 게임 데이터 파일의 디스크 경로입니다. 비면 열린 파일이 없다. */
        const DiskPath& getGameDataPath() const { return _gameData.getPath(); }
        /**
         * @brief 열린 파일에 원문을 씁니다(Save File 단추 · `saveDocument`). XML 로 읽히지 않는 원문은 쓰지 않습니다 — 게임이 다음에 읽지 못하는 파일을 만들지 않는다. dirty 가 남아 저장 확인이 다시 묻습니다.
         * @return 썼으면 true 입니다. 열린 파일이 없으면 false 입니다.
         */
        [[nodiscard]] bool saveGameDataFile( AssetWriter& writer );
        /** @brief 다음 `pollBackgroundJobs` 가 파일 목록을 다시 읽게 합니다(Refresh Files 단추). */
        void reloadGameDataFiles();
        /** @brief 원문 글 상자가 직접 고치는 글입니다(프레임마다 복사하지 않고, 길이 상한이 없다). 고쳤으면 `commitGameDataRawEdit` 을 부릅니다. */
        string&                editGameDataRawText() { return _gameData.editRawText(); }
        const CatalogDocument& getGameDataDocument() const { return _gameData.getTable(); }
        /** @brief 표 편집기가 직접 고치는 문서입니다. 고쳤으면 `commitGameDataTableEdit` 을 부릅니다. */
        CatalogDocument& editGameDataDocument() { return _gameData.editTable(); }
        /** @brief 글 상자가 `editGameDataRawText` 를 고친 뒤 문서를 그 글로 맞추고 dirty 로 만듭니다. */
        void commitGameDataRawEdit();
        /** @brief 표 편집기가 문서를 고친 뒤 원문을 문서 글로 맞추고 dirty 로 만듭니다. */
        void commitGameDataTableEdit();
        /** @brief 열린 게임 데이터 파일의 원문입니다(문서 되돌리기의 글). 열린 파일이 없으면 빈 글입니다. */
        string captureGameDataText() const { return _gameData.getPath().empty() ? string{} : _gameData.getRawText(); }
        /** @brief 되돌리기가 준 원문 @p text 로 문서를 맞춥니다. dirty 는 저장한 글과 다를 때만이고, 표 편집기 상태는 다시 잡는다(`getGameDataLoadCount` 가 는다). */
        [[nodiscard]] bool applyGameDataText( string_view text );
        /** @brief 게임 데이터 문서를 새로 읽은(또는 되돌린) 횟수입니다. 늘면 패널이 표 편집기 상태를 지운다. */
        uint32 getGameDataLoadCount() const { return _gameData.getLoadCount(); }

    private:
        /**
         * @class GameDataFile
         * @brief 열린 게임 데이터 파일 하나입니다 — 경로 · 원문 · 저장한 원문 · 표 문서가 늘 같은 파일의 것이다.
         * @details 원문과 표 문서는 같은 글의 두 모습이라 한쪽을 고치면 `sync…` 로 다른 쪽을 맞춘다. 편집 알림은 바깥이 한다.
         */
        class GameDataFile
        {
        public:
            GameDataFile();
            ~GameDataFile();
            GameDataFile( const GameDataFile& )            = delete; // 표 문서가 이 객체의 기록 · 부모 읽기를 가리킨다
            GameDataFile& operator=( const GameDataFile& ) = delete;

            const DiskPath&        getPath() const { return _path; }
            const string&          getRawText() const { return _rawText; }
            string&                editRawText() { return _rawText; }
            const CatalogDocument& getTable() const { return _table; }
            CatalogDocument&       editTable() { return _table; }
            uint32                 getLoadCount() const { return _loadCount; }
            bool                   isDirty() const { return _bDirty; }

            /** @brief 읽은 파일 @p file 을 저장된 내용으로 두고 문서를 다시 엽니다(깨진 원문도 글 상자로 고치게 열린다). */
            void open( DataTableGameDataFile&& file );
            /** @brief 열린 파일에 원문을 씁니다. 규칙은 `DataTableViewModel::saveGameDataFile` 에 있다. */
            [[nodiscard]] bool save( AssetWriter& writer );
            /** @brief 고친 원문으로 표 문서를 맞추고 dirty 로 만듭니다. */
            void syncTableFromRawText();
            /** @brief 고친 표 문서로 원문을 맞추고 dirty 로 만듭니다. */
            void syncRawTextFromTable();
            /** @brief 되돌리기가 준 원문 @p text 로 맞춥니다. dirty 는 저장한 글과 다를 때만입니다. */
            void restoreText( string_view text );

        private:
            DiskPath                   _path; ///< 디스크 경로(문서 패널이 정한 문서를 푼 자리)
            string                     _rawText;
            string                     _savedRawText;
            unique_ptr<CommandStack>   _pDraftStack;       ///< 표 문서의 자체 기록. 되돌리기는 편집 알림(`DocumentEditRecorder`)이 문서 글로 패널 스택에 올리므로 이 기록은 쓰지 않는다(View 가 이 헤더를 보므로 앞 선언만 둔다)
            DataInheritanceAssetSource _inheritanceSource; ///< 표 행 `_base` 의 부모 파일을 읽는 곳
            CatalogDocument            _table;
            uint32                     _loadCount;
            uint8                      _bDirty : 1;
        };

        expected<ReadResult, string> readDocument( string_view path, DataTableGameDataFile& outStaged, string& outStatus ) const override;
        void                         applyDocument( string_view path, DataTableGameDataFile&& staged, ReadResult result ) noexcept override;
        /** @brief 프로젝트 목록을 바꿉니다. 고른 번호가 목록 밖이면 0 번으로 돌아갑니다. */
        FUNCTION( TestCallable )
        void setLocalizationProjects( vector<string> listProject );
        /**
         * @brief 백그라운드 읽기의 결과 @p sheet 를 받습니다. 받았으면 true 입니다.
         * @param requestedProjectIndex 그 읽기를 건 때의 프로젝트 번호입니다. 그 사이 다른 프로젝트를 골랐으면 버린다 — 받으면 콤보는 새 프로젝트인데 표는 앞 프로젝트이고, 저장도 앞 프로젝트로 간다.
         *        고친 것이 남았어도 버린다.
         */
        FUNCTION( TestCallable )
        bool acceptLoadedSheet( int32 requestedProjectIndex, LocalizationSheet&& sheet );
        /** @brief 도구 @p tool 이 끝났을 때 할 일입니다. @p bDirty 는 그때 화면 표에 저장하지 않은 편집이 있는지입니다. */
        [[nodiscard]] FUNCTION( TestCallable )
        static LocalizationReloadResult computeReloadResult( LocalizationTool tool, bool bDirty );
        /** @brief 파일 목록을 바꿉니다. 열린 파일과 고친 글은 그대로입니다(경로로 연 파일이라 목록 순서와 무관하다). */
        FUNCTION( TestCallable )
        void setGameDataFiles( vector<GameDataFileEntry> listFile );

    private:
        /** @brief 레코드 @p key 의 전(@p before, 없으면 더한 키) · 후(@p after, 없으면 지운 키)를 한 단계로 올립니다. */
        void pushRecordStep( string_view label, const optional<LocalizationRecord>& before, const optional<LocalizationRecord>& after, size_t recordIndex );
        /** @brief 쥔 레코드 편집을 위젯 상태와 무관하게 끝냅니다. 고친 것이 있으면 한 단계로 올리고 쥔 값을 비운다. */
        void commitPendingRecordEdit();
        /** @brief 레코드 @p key 를 @p pRecord 로 둡니다(없으면 지운다). @p recordIndex 는 다시 넣을 자리다. */
        void applyRecord( const string& key, const shared_ptr<const LocalizationRecord>& pRecord, size_t recordIndex );
        /** @brief 키 @p key 의 자리입니다. 없으면 비어 있습니다. */
        optional<size_t> findRecordIndex( string_view key ) const;
        /** @brief 표가 바뀌었음을 알립니다(`getSheetRevision` 이 오른다). 표를 바꾸는 이 클래스의 길이 모두 부른다. */
        void markSheetChanged() { ++_sheetRevision; }
        /** @brief 현지화 되돌리기 기록과 쥔 편집을 버립니다(표를 새로 읽을 때). */
        void clearLocalizationHistory();
        /** @brief 끝난 도구의 결과를 받아 상태 줄을 적고, 파일을 고친 도구면 표를 다시 읽습니다. */
        void collectLocalizationToolResult();

    private:
        unique_ptr<EditorStateTextHistory>                                     _pLocalizationHistory;
        unique_ptr<EditorExternalToolJob>                                      _pLocalizationToolJob;
        optional<LocalizationRecord>                                           _pendingRecord;      ///< 칸이 활성이 될 때의 값(편집 전)
        string                                                                 _pendingRecordLabel; ///< 쥔 편집의 되돌리기 이름(비면 아직 고치지 않았다)
        Delegate<EditInteraction()>                                            _readInteraction;    ///< 생성자의 @p readInteraction
        string                                                                 _localizationToolStatus;
        LocalizationTool                                                       _runningTool;
        const DocumentEditRecorder*                                            _pRecorder; ///< 편집 알림 창구(문서 패널이 쥔다)
        LocalizationSheet                                                      _localizationSheet;
        vector<string>                                                         _listLocalizationProject;
        vector<GameDataFileEntry>                                              _listGameDataFile;
        GameDataFile                                                           _gameData;        ///< 열린 게임 데이터 파일
        EditorBackgroundJob<string, LocalizationSheet>                         _localizationJob; ///< 프로젝트 읽기(워커, `EditorLocalizationCommands::loadLocalizationJob`)
        EditorBackgroundJob<vector<GameDataFolder>, vector<GameDataFileEntry>> _gameDataJob;     ///< XML 목록 읽기(워커, `EditorLocalizationCommands::collectGameDataJob`)
        ListSelection                                                          _selectedProjectIndex;
        int32                                                                  _requestedProjectIndex; ///< 돌고 있는 읽기를 건 때의 프로젝트 번호(`acceptLoadedSheet`)
        uint32                                                                 _sheetRevision;         ///< `getSheetRevision`
        uint8                                                                  _bLocalizationLoaded : 1;
        uint8                                                                  _bGameDataLoaded     : 1;
        uint8                                                                  _bLocalizationDirty  : 1;
    };
} // namespace sw::editor
