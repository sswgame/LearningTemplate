/**
 * @file DataTableViewModel.h
 * @brief 데이터 테이블 창의 모델 — 게임 데이터 XML 파일 목록 · 고른 파일의 원문 · 표 문서와, 현지화 표(`LocalizationSheetEditModel`)까지 함께 하는 저장 · 미저장 · 백그라운드 읽기. ImGui 를 모릅니다.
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
#include "Editor/Base/Workspace/Undo/EditInteraction.h"
#include "Editor/Panels/Asset/Catalog/Model/CatalogDocument.h"
#include "Editor/Panels/Asset/DataTable/Model/LocalizationSheetEditModel.h"

#include "Engine/Data/Serialization/Inherit/DataInheritance.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    class CommandStack;
} // namespace sw

namespace sw::editor
{
    class AssetWriter;
    class DocumentEditRecorder;

    /** @brief 읽은 게임 데이터 파일 하나입니다(`DataTableViewModel::readDocument` 가 채운다). */
    struct DataTableGameDataFile
    {
        DiskPath _diskPath{}; ///< 읽은 파일의 디스크 자리(저장이 쓰는 자리)
        string   _text{};
    };

    /**
     * @class DataTableViewModel
     * @brief 데이터 테이블 창의 상태와 명령입니다. 파일 머리말 참고.
     * @details 두 문서(현지화 표 · 게임 데이터)를 한 창이 들고 한 번에 저장한다. 현지화 표의 명령은 `editLocalization` 으로 바로 부른다. 어느 게임 데이터 파일을 여는지는 패널의 문서 기반(`EditorDocumentPanel`)이 정하고,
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
         * @param readInteraction `LocalizationSheetEditModel::flushRecordEdit` 가 쥔 레코드 편집을 올릴지 정할 때 읽는 위젯 상호작용입니다. 창은 `EditorWidgets::getEditInteraction` 을 건다.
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
        bool isGameDataDirty() const { return _gameData.isDirty(); }
        bool isAnyDirty() const { return _localization.isDirty() || _gameData.isDirty(); }

        /** @brief 현지화 표의 편집 모델입니다. 읽기 · 저장은 이 모델의 `pollBackgroundJobs` · `saveDocument` 가 게임 데이터와 함께 돌린다. */
        LocalizationSheetEditModel&       editLocalization() { return _localization; }
        const LocalizationSheetEditModel& getLocalization() const { return _localization; }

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
        /** @brief 파일 목록을 바꿉니다. 열린 파일과 고친 글은 그대로입니다(경로로 연 파일이라 목록 순서와 무관하다). */
        FUNCTION( TestCallable )
        void setGameDataFiles( vector<GameDataFileEntry> listFile );

    private:
        LocalizationSheetEditModel                                             _localization; ///< 현지화 표(여러 파일 묶음)의 편집 모델
        const DocumentEditRecorder*                                            _pRecorder;    ///< 편집 알림 창구(문서 패널이 쥔다)
        vector<GameDataFileEntry>                                              _listGameDataFile;
        GameDataFile                                                           _gameData;    ///< 열린 게임 데이터 파일
        EditorBackgroundJob<vector<GameDataFolder>, vector<GameDataFileEntry>> _gameDataJob; ///< XML 목록 읽기(워커, `EditorLocalizationCommands::collectGameDataJob`)
        uint8                                                                  _bGameDataLoaded : 1;
    };
} // namespace sw::editor
