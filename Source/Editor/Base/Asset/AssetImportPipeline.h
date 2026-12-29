/**
 * @file AssetImportPipeline.h
 * @brief 원본 폴더(`Content/<x>/raw/<종류>/`)와 임포트 결과(`Content/<x>/resource/<종류>/`, 원본과 같은 콘텐츠 id)를 내용 해시 스탬프(`import.stamp`)로 대조하고, 어긋난 것을 임포트하는 공통 절차입니다.
 * @details 텍스처(`textures/` 원본 → DDS)와 모델(`models/` 원본 → `.mesh`)이 같은 절차를 쓴다. 종류마다 다른 것은 `IAssetSourceImporter` 가 답한다.
 *          원본 확장자, 결과 경로, 원본 해시, 임포트 자체가 그 예다. 폴더 스캔, 스탬프 읽기와 쓰기, 어긋남 판정은 여기에 한 벌만 있다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Base/expected.h"
#include "Core/Concurrency/StopToken.h"
#include "Core/Container/pair.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/File/FileWritePolicy.h"
#include "Core/Path/AbsolutePath.h"

#include "Editor/Base/Asset/AssetWriter.h"

#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    class AssetPaths;
    class DerivedDataCache;
    class TaskSubsystem;
} // namespace sw

namespace sw::editor
{
    /** @brief Apply 임포트가 고칠 원본 `.meta` 한 장입니다(산출물 표). 부른 쪽이 `AssetImportSummary::writePendingMeta` 로 쓴다. */
    struct AssetMetaPendingWrite
    {
        AbsolutePath _metaPath;
        string       _assetPath; ///< 원본 에셋 경로(문제 줄에 쓴다)
        string       _readText;  ///< 고친 글을 만든 바탕 — 그 사이 바뀌었으면 쓰지 않는다(`AssetImportPipeline::replaceMetaText`)
        string       _text;
    };

    /** @brief 제 산출물이 아닌 파일을 덮게 되어 임포트하지 않은 원본 하나입니다(`AssetImportSummary::_listOverwriteRefused`). */
    struct AssetOverwriteRefusal
    {
        string               _assetPath;  ///< 원본 에셋 id
        vector<AbsolutePath> _listTarget; ///< 덮게 될 파일(곁 `.meta` 를 든 손 에셋, `AssetIdentityRules::hasOwnIdentity`)
    };

    /**
     * @struct AssetImportSummary
     * @brief 일괄 임포트 한 번의 결과입니다. `_listProblem` 이 비어 있어야 원본과 임포트 결과가 맞습니다.
     */
    struct AssetImportSummary
    {
        /** @brief 사람이 읽을 수 있는 한 줄 메시지의 목록입니다. CheckOnly 는 어긋남을, Apply 는 임포트하지 못한 것을 담습니다. */
        vector<string> _listProblem;
        /** @brief 취소로 보지 않은 원본(에셋 경로)입니다(`AssetImportControl`). 스탬프 줄은 그대로다. */
        vector<string> _listSkippedPath;
        /** @brief 이번에 본 원본(에셋 경로 — 규칙을 고르는 경로)의 정렬한 목록입니다. 뒤에 원본 전체를 보는 일(죽은 규칙)이 트리를 다시 훑지 않는다. */
        vector<string> _listSourcePath;
        /**
         * @brief 아직 쓰지 않은 원본 `.meta` 산출물 표입니다(`importAll` · `importSources` 의 Apply 가 모은다). 쓰는 길은 `writePendingMeta` 하나다.
         * @details 커밋하는 파일이라 테스트 · 자동 실행(`-unattended` · `-scenario`)이 고치면 저장소가 더러워진다. 사람이 돌린 실행(`App --import-*` · 에디터 핫 리로드 · 콘솔 명령)만 쓴다.
         *          쓰지 않아도 읽는 쪽은 같은 GUID 를 얻는다(`AssetMeta::findOutputGUID`). 표가 모자라면 `--check-*` 가 알린다.
         */
        vector<AssetMetaPendingWrite> _listPendingMeta;
        /**
         * @brief 제 산출물이 아닌 파일을 덮게 되어 임포트하지 않은 원본입니다. 같은 일이 `_listProblem` 에도 한 줄로 있다.
         * @details 언리얼 임포트의 덮어쓰기 확인 자리다. 에디터는 확인 창이 묻고 덮으라는 답이면 `AssetImportPipeline::removeOverwriteTargets` 뒤 다시 임포트한다.
         *          `App --import-*` 는 묻지 않고 그 파일을 로그 줄로 남겨 실패한다 — 명령줄에서 묻는 일은 `py -3 -m Scripts import-assets` 가 한다.
         */
        vector<AssetOverwriteRefusal> _listOverwriteRefused;
        uint32                        _sourceCount;
        uint32                        _importedCount;

        AssetImportSummary()
            : _listProblem{}
            , _listSkippedPath{}
            , _listSourcePath{}
            , _listPendingMeta{}
            , _listOverwriteRefused{}
            , _sourceCount{ 0 }
            , _importedCount{ 0 }
        {
        }

        bool isClean() const { return _listProblem.empty(); }

        /** @brief 다른 종류의 요약 @p other 의 수 · 문제 · 대기 `.meta` 를 이 요약에 더합니다. 원본 목록(`_listSourcePath`)은 종류마다 따로라 더하지 않는다. */
        void append( AssetImportSummary other );
        /** @brief 대기 중인 `.meta` 를 쓰고 비웁니다(자동 실행도 쓴다). 쓰지 못한 것은 `_listProblem` 에 더한다. */
        void writePendingMeta();

        /** @brief 시작하지 못한 임포트의 요약입니다(문제 한 줄 — 예: DDC 설정을 읽지 못했다). */
        static AssetImportSummary makeFailed( string problem )
        {
            AssetImportSummary summary;
            summary._listProblem.push_back( std::move( problem ) );
            return summary;
        }
    };

    /**
     * @struct AssetImportControl
     * @brief 부른 쪽이 도는 일괄 임포트를 멈추고 진행을 읽는 자리입니다. 임포트 도중인 원본은 끝까지 가고, 남은 원본은 건너뛴다(`AssetImportSummary::_listSkippedPath`).
     */
    struct AssetImportControl
    {
        StopToken       _cancel{};                  ///< 부른 쪽의 취소
        StopToken       _shutdown{};                ///< 에디터 종료
        atomic<uint32>* _pFinishedCount{ nullptr }; ///< 끝난 원본 수(빌림, 아무 스레드나 더한다). nullptr 이면 세지 않는다

        bool isCanceled() const { return _cancel.isStopRequested() || _shutdown.isStopRequested(); }
        void recordFinished() const
        {
            if ( _pFinishedCount != nullptr )
                _pFinishedCount->fetch_add( 1, std::memory_order_relaxed );
        }
    };

    /** @brief 바뀐 원본 하나와 그 결과입니다(`AssetSourceBatch`, 임포트 잡 결과 `EditorAssetImportResult` 의 원소). */
    struct AssetSourceBatchItem
    {
        string               _relativePath{};        ///< 콘텐츠 루트 기준 원본 경로
        bool                 _bRan{ false };         ///< 임포터가 보았다(취소로 건너뛰었으면 false — 부른 쪽이 다시 요청한다)
        bool                 _bHandled{ false };     ///< 임포터가 원본으로 처리했다 — 임포트했거나 임포트하지 않는다고 알렸다(false 면 부른 쪽이 캐시를 다시 읽어야 한다)
        vector<AbsolutePath> _listOverwriteTarget{}; ///< 덮게 될 제 산출물이 아닌 파일(`AssetImportSummary::_listOverwriteRefused`) — 있으면 임포트하지 않았다
    };

    /** @brief 바뀐 파일 하나가 다시 임포트해야 하는 원본들입니다. 입력 파일을 쓰는 원본은 잡이 역참조(`AssetImportInputIndex`)로 따로 올린다. */
    struct AssetSourceBatchEntry
    {
        size_t         _itemIndex{ 0 }; ///< `AssetSourceBatch::_listItem` 의 번호
        vector<string> _listSourcePath; ///< 콘텐츠 루트 기준
    };

    /** @brief 임포터가 묶음의 파일 하나를 어떻게 보는지입니다(`AssetSourceBatch::collectSourceEntries`). */
    ENUM()
    enum class AssetSourcePick : uint8
    {
        NotSource, ///< 제 원본이 아니다 — 부른 쪽이 캐시를 다시 읽는다
        Refused,   ///< 제 원본이지만 임포트하지 않는다(고른 쪽이 이유를 남겼다)
        Source,    ///< 임포트한다
    };

    /**
     * @struct AssetSourceBatch
     * @brief 에디터 핫 리로드가 한 임포터에 한 번에 넘기는 바뀐 원본들입니다(`TextureImporter::importChangedSources` 등). 워커에서 불린다.
     * @details 원본마다 따로 부르지 않는다 — 한 묶음이라야 같은 원본 폴더의 스탬프를 한 번에 쓰고, 다른 원본의 결과를 읽는 원본(장비 메시 → 몸 메시)이 그 원본 뒤에 임포트된다(`AssetImportPipeline::importSources`).
     *          같은 묶음 안의 원본은 순서대로 처리해 `import.stamp` 충돌과 오래된 의존 산출물 참조를 막는다.
     */
    struct AssetSourceBatch
    {
        vector<AssetSourceBatchItem> _listItem;
        const AssetPaths&            _assetPaths;   ///< 경로 상태(엔진 수명) — 워커는 찾지 않고 요청한 스레드가 넣는다
        TaskSubsystem*               _pTaskManager; ///< 원본을 나눠 돌 작업 시스템(빌림 — 요청한 스레드가 찾는다). nullptr 이면 차례로 돈다
        AssetImportControl           _control;
        vector<AbsolutePath>         _listDigestPath; ///< 이 묶음이 대조한 원본 폴더의 기록 파일(`AssetImportPipeline::importChangedSources` 가 채운다). 잡이 입력 역참조를 이것으로 고친다

        // 경로 상태는 임포터가 반드시 역참조한다 — 빠뜨린 묶음을 만들 수 없게 생성자에서 참조로 받는다.
        AssetSourceBatch( const AssetPaths& assetPaths, TaskSubsystem* pTaskManager )
            : _listItem{}
            , _assetPaths{ assetPaths }
            , _pTaskManager{ pTaskManager }
            , _control{}
            , _listDigestPath{}
        {
        }

        /**
         * @brief 모든 줄을 본 것(`_bRan`)으로 적고, @p pickSource(콘텐츠 경로 → `AssetSourcePick`)가 제 원본으로 본 줄을 처리한 것(`_bHandled`)으로 적습니다.
         * @return `Source` 로 고른 줄의 임포트 목록입니다(`AssetImportPipeline::importChangedSources` 에 넘긴다).
         */
        template <typename TPickSource>
        [[nodiscard]] vector<AssetSourceBatchEntry> collectSourceEntries( TPickSource&& pickSource )
        {
            vector<AssetSourceBatchEntry> listEntry;
            for ( size_t itemIndex = 0; itemIndex < _listItem.size(); ++itemIndex )
            {
                AssetSourceBatchItem& item = _listItem[itemIndex];
                const AssetSourcePick pick = pickSource( string_view{ item._relativePath } );
                item._bRan                 = true;
                item._bHandled             = pick != AssetSourcePick::NotSource;
                if ( pick == AssetSourcePick::Source )
                    listEntry.push_back( AssetSourceBatchEntry{ itemIndex, vector<string>{ item._relativePath } } );
            }
            return listEntry;
        }
        /** @brief 위와 같되 @p pfnIsSource 가 true 인 줄이 모두 임포트할 원본입니다. */
        [[nodiscard]] vector<AssetSourceBatchEntry> collectSourceEntries( bool ( *pfnIsSource )( string_view ) )
        {
            return collectSourceEntries( [pfnIsSource]( string_view path )
            { return pfnIsSource( path ) ? AssetSourcePick::Source : AssetSourcePick::NotSource; } );
        }
    };

    /**
     * @struct AssetImportInputList
     * @brief 원본 하나가 해시에 섞은 입력입니다(`IAssetSourceImporter::computeSourceHash`). 디스크 파일은 경로로, 다른 에셋은 에셋 참조 글로 든다.
     * @details 에셋은 GUID 참조(`guid:<32자>`)로 적으면 그 에셋을 옮겨도(move-asset) 기록이 깨지지 않는다 — 정체성이 없을 때만 경로 id 다(`addAsset`).
     */
    struct AssetImportInputList
    {
        vector<AbsolutePath> _listFile;    ///< 디스크 입력 파일(원본과 같은 뿌리 아래만 기록에 오른다)
        vector<string>       _listAssetID; ///< 에셋 입력의 참조 글(`guid:<32자>` 또는 에셋 id)

        /** @brief 에셋 id 또는 참조 글 @p reference 를 입력으로 더합니다. 경로 id 면 프로세스 색인(`AssetIndex`)에서 GUID 를 찾아 GUID 참조로 바꾼다(워커에서도 읽는 표다). */
        void addAsset( string_view reference );
    };

    /**
     * @class IAssetSourceImporter
     * @brief 원본 종류 하나가 일괄 임포트(`AssetImportPipeline::importAll`)에 제공하는 함수들입니다.
     * @details 임포터 규칙(일괄 임포트는 원본 파일을 병렬로 임포트한다).
     *          - 모든 `const` 함수는 여러 스레드에서 동시에 불립니다. 임포터는 무상태여야 합니다. 원본 하나의 결과는 반환값으로만 돌려주고(공유 가변 상태 · 함수 밖 static 금지),
     *            로그는 마음대로 남깁니다(로거는 스레드 안전입니다).
     *          - 원본 하나의 임포트는 자기 결과 경로(`makeImportedPath` 에서 확장자를 뗀 경로와 그 아래 옆 폴더, 그 경로를 비춘 형식 폴더 · 꺼낸 이미지 폴더)에만 쓰고 지웁니다. 같은 경로(또는 그 아래)를 쓰는 원본들은 일괄 임포트가
     *            한 사슬로 묶어 한 스레드가 파일 순서대로 임포트합니다.
     *          - 다른 원본의 임포트 결과를 읽는 순서 의존(장비 메시가 몸 메시를 읽는다)은 `hasOrderDependency` 로 드러냅니다. 그 원본은 의존이 없는 원본이 모두 끝난 뒤 병렬로 임포트합니다.
     *            의존 대상 자신은 의존이 없어야 합니다(의존하는 원본끼리는 순서가 없습니다).
     */
    class IAssetSourceImporter
    {
    public:
        IAssetSourceImporter()          = default;
        virtual ~IAssetSourceImporter() = default;

        IAssetSourceImporter( const IAssetSourceImporter& )            = delete;
        IAssetSourceImporter& operator=( const IAssetSourceImporter& ) = delete;

        /** @brief 원본을 두는 폴더 이름입니다("textures", 정체성 규칙 `AssetIdentity.json` 의 `AssetImportedFolder::_folder`). 결과는 `Content/` 의 같은 콘텐츠 경로다. */
        virtual string_view getSourceFolderName() const = 0;
        /** @brief 스탬프의 헤더 줄입니다. 형식이나 판정이 바뀌면 올립니다. 이전 스탬프는 모두 어긋남이 되어 한 번 다시 임포트합니다. */
        virtual string_view getDigestHeader() const = 0;
        /** @brief 원본 폴더마다 하나 두는 스탬프 파일 이름입니다. 같은 원본에서 다른 결과를 내는 종류(텍스처 형식 변형)만 자기 이름을 씁니다. */
        virtual string_view getDigestFileName() const { return "import.stamp"; }
        /** @brief 문제 메시지에 쓰는 결과의 이름입니다("DDS", "메시"). */
        virtual string_view getImportedLabel() const = 0;
        /** @brief 임포트하는 원본 확장자인지 확인합니다. `import.stamp` 같은 파일은 원본이 아닙니다. */
        virtual bool isSourceFile( string_view path ) const = 0;
        /** @brief 콘텐츠 루트 @p contentRoot 기준 원본 @p sourcePath 의 결과 경로(`Content/` 의 같은 콘텐츠 경로)를 반환합니다. 원본 폴더 구간이 없으면 빈 경로입니다. */
        virtual AbsolutePath makeImportedPath( const AbsolutePath& contentRoot, const AbsolutePath& sourcePath ) const = 0;
        /**
         * @brief 원본 바이트, 적용한 규칙, 임포터 버전을 섞은 해시입니다. 읽지 못하면 0 이고, 일괄 임포트는 그 원본을 임포트하지 않고 문제로 알린다.
         * @param outInput 원본 말고 해시에 바이트를 섞는(섞을 수 있는) 입력을 더합니다(곁 파일 · 팩 입력 · 외부 버퍼 · 다른 에셋). 아직 없는 선택 파일도 그 자리를 적는다 — 새로 만들어도 다시 임포트한다.
         * @details 일괄 임포트가 이 목록을 스탬프의 그 원본 줄 아래에 적고(`@ <경로>` · `@ guid:<32자>`), 감시 임포트가 입력 → 원본 역참조(`AssetImportInputIndex`)를 그 기록에서 짓는다. 해시에 섞는 것과 적는 것이 한 함수라 어긋나지 않는다.
         */
        virtual uint64 computeSourceHash( const AbsolutePath& sourcePath, string_view assetPath, AssetImportInputList& outInput ) const = 0;
        /**
         * @brief 임포트 결과의 해시입니다. 결과 파일(`makeImportedPath`)이 없거나 `hasAllOutputs` 가 false 면 0 입니다.
         * @details 결과 목록(`collectImportedFiles`)의 파일을 모두 이름과 바이트로 섞는다. 해시 · DDC 덩어리 · 고아 거두기가 같은 목록을 보므로 임포터가 쓴 파일이 해시에서 빠지지 않는다.
         *          결과가 파일 하나면 그 파일의 바이트 해시 그대로다. 임포터는 이 함수를 덮어쓰지 않고 목록과 `hasAllOutputs` 로만 답한다.
         */
        uint64 computeImportedHash( const AbsolutePath& importedPath ) const;
        /**
         * @brief 임포트 결과 파일(절대 경로) 목록입니다. 기본은 결과 파일 하나입니다(있으면). 임포트가 쓰는 파일을 모두 담는다(`computeImportedHash` 가 이 목록을 섞는다).
         * @details DDC 가 이 파일들을 (이름, 바이트) 한 덩어리로 담고 히트에서 그대로 되살린다. 빠진 파일은 히트 뒤에 없다.
         */
        virtual void collectImportedFiles( const AbsolutePath& importedPath, vector<AbsolutePath>& outListPath ) const;
        /**
         * @brief 디스크를 훑어 만드는 결과 목록으로는 빠졌는지 모르는 산출물이 모두 있으면 true 입니다(기본 true). false 면 결과 해시가 0(결과 없음)이라 다시 임포트한다.
         * @details 모델이 해당한다. 꺼낸 이미지 원본(`Content/<x>/raw/textures/<모델>/…`)은 곁 `.meta` 가 쓰임을 선언해야 텍스처로 임포트되는데, DDC 덩어리는 이미지 바이트만 들고 서술은 들지 않는다.
         */
        virtual bool hasAllOutputs( [[maybe_unused]] const AbsolutePath& importedPath ) const { return true; }
        /** @brief DDC 키에 넣는 임포터 코드 지문(`CookCodeDigest::find`)입니다. 0 이면 `Config/Build/CookCodeInputs.json` 에 없는 것이라 DDC 를 쓰는 임포트가 오류로 멈춥니다. */
        virtual uint64 findCodeDigest() const = 0;
        /**
         * @brief 결과 글에 자기 에셋 경로가 박히면 true 입니다(기본 false). 모델은 클립 · 머티리얼 · 텍스처 경로를 적는다.
         * @details true 면 DDC 키에 에셋 경로를 넣고 결과 파일 이름을 콘텐츠 루트 기준으로 담는다. false 면 경로를 키에 넣지 않아 복제본 · 옮긴 원본도 같은 항목을 쓰고
         *          (유니티는 GUID 를 넣어 복제본을 다시 임포트한다), 결과 파일 이름은 결과 폴더 기준이다.
         */
        virtual bool isImportedPathEmbedded() const { return false; }
        /**
         * @brief 이 원본의 임포트가 다른 원본의 임포트 결과를 읽으면 true 입니다(기본은 false). 클래스 설명의 임포터 규칙을 보십시오.
         * @details 병렬 구간의 워커가 부른다. 읽는 대상이 같은 실행에서 임포트될 수 있으면 그 결과가 먼저 나와야 하므로 데이터로 드러낸다. 조용히 두면 병렬 구간에서 읽는 쪽이 옛 결과를 본다.
         */
        virtual bool hasOrderDependency( [[maybe_unused]] const AbsolutePath& sourcePath, [[maybe_unused]] string_view assetPath ) const { return false; }
        /**
         * @brief 원본 하나를 결과 경로로 임포트합니다.
         * @details 스레드 계약: 워커에서 서로 다른 원본에 대해 동시에 불린다(같은 결과 경로를 쓰는 원본은 한 스레드가 순서대로). 이 임포터의 공유 상태, `AssetPaths` 의 전역 쓰기,
         *          에디터 서비스 범위(`findEditorScope`)를 건드리지 않는다.
         */
        [[nodiscard]] virtual bool importSource( const AbsolutePath& sourcePath, const AbsolutePath& importedPath, string_view assetPath ) const = 0;
    };

    /**
     * @struct AssetImportPipeline
     * @brief 원본 폴더를 스캔해 스탬프와 대조하고 어긋난 것을 임포트합니다.
     */
    struct AssetImportPipeline
    {
        /**
         * @brief 콘텐츠 루트 아래 모든 원본 폴더(@p importer 의 이름)의 원본을 그 폴더의 장부 `import.stamp`(`Content/` 의 같은 콘텐츠 폴더, 유니티 ArtifactDB 자리)와 대조합니다.
         *        @p mode 가 Apply 이면 어긋난 것을 임포트합니다.
         * @details 스탬프는 머리 줄 · 원본 폴더 줄(`< <원본 폴더 id>`) 뒤에 원본마다 `<원본 해시> <결과 해시> <원본 폴더 기준 상대 경로>` 한 줄이고, 그 아래 `@ <입력 경로>` 줄이 원본 해시에 섞은 입력 파일이다(`computeSourceHash`). 원본 해시에는 규칙과 임포터 버전이 섞이므로 규칙만
         *          바꿔도 어긋남이고, 결과 해시 덕분에 결과를 손댄 경우도 잡힌다. 판정은 파일 시간이 아니라 내용으로 한다. 원본과 결과를 둘 다 커밋하므로
         *          `git` 이 시간 순서를 임의로 뒤집기 때문이다. 원본이 사라진 스탬프 줄도 어긋남이다. Apply 는 그 줄과 함께 결과(파일 · 옆 폴더)를 지운다 —
         *          남기면 지운 원본의 결과가 커밋에 남아, 지운 원본을 아직 가리키는 칸이 참조 검사에 걸리지 않는다. 스탬프는 내용이 바뀔 때만 쓴다.
         *          원본 `.meta` 의 산출물 표는 쓰지 않고 `AssetImportSummary::_listPendingMeta` 에 모은다(부른 쪽이 `writePendingMeta` 를 부른다).
         *
         *          원본 파일은 병렬로 임포트하고 합치기는 직렬로 한다. 모든 원본 폴더의 파일을 한 목록으로 모아 사슬(같은 결과 자리에 쓰는 파일의 묶음)을 만든 뒤 사슬 단위로 작업 시스템(@p pTaskManager)과
         *          나눠 돌고(해시 계산 · 대조 · 임포트가 한 파일의 일이고 큰 원본부터다), `IAssetSourceImporter::hasOrderDependency` 인 원본은 나머지가 모두 끝난 둘째 단계에서 병렬로 돈다.
         *          파일마다 결과가 자기 칸에 담기고 요약(`_listProblem` 의 순서 · 카운터)과 스탬프 표는 파일 순서대로 합치므로, 결과 바이트 · 스탬프 · 요약은 직렬로 돌 때와 같다.
         *          작업 시스템이 없으면(테스트 하니스 · 서비스 연결 전) 이 스레드가 사슬을 파일 순서대로 돈다. 임포터 로그의 줄 순서만 병렬로 돌 때 파일 사이에서 섞인다.
         * @param contentRoot `Content/` 의 절대 경로
         *
         *          어긋난 원본은 임포트하기 전에 @p derivedDataCache 를 찾고, 미스면 임포트한 뒤 넣는다(Apply 만). 키 = 임포터 스탬프 머리 + 코드 지문 + 원본 해시
         *          (원본 바이트 · 규칙 · 임포터 판 · 대상 형식) + (`isImportedPathEmbedded` 면) 에셋 경로. 히트는 임포터를 부르지 않고 결과 파일을 되살린다.
         * @param pTaskManager 사슬을 나눠 돌 작업 시스템(빌림, nullptr 이면 이 스레드가 직렬로). 부르는 쪽이 찾아 넘긴다 — 워커에서 불릴 수 있어 여기서는 에디터 서비스 범위(`findEditorScope`)를 읽지 않는다.
         * @param derivedDataCache 결과를 찾고 넣는 DDC(보통 `DerivedDataCache::open` — 부르는 쪽이 읽어 넘긴다, 테스트는 임시 폴더 층)
         */
        [[nodiscard]] static AssetImportSummary importAll( const AbsolutePath& contentRoot, const IAssetSourceImporter& importer, WriteMode mode, TaskSubsystem* pTaskManager,
                                                           const DerivedDataCache& derivedDataCache );
        /** @brief 위와 같되 DDC 는 임포트 칸(`DerivedDataBucket::Import`)을 엽니다. 설정을 읽지 못하면 "DDC config: …" 문제 하나인 실패 요약입니다. */
        [[nodiscard]] static AssetImportSummary importAll( const AbsolutePath& contentRoot, const IAssetSourceImporter& importer, WriteMode mode, TaskSubsystem* pTaskManager );

        /**
         * @brief @p listAssetPath(콘텐츠 루트 기준, 구분자 · 대소문자 무시)의 원본만 스탬프와 대조하고 어긋났으면 임포트합니다(Apply). 에디터 핫 리로드가 바뀐 원본만 임포트하는 길입니다.
         * @details 루트 전체를 훑는 `importAll` 은 비용이 바뀐 파일 수가 아니라 원본 수에 비례한다. 이쪽은 범위 안 원본이 든 원본 폴더만 목록을 내고 범위 밖 원본은 읽지 않는다.
         *          스탬프를 쓰는 길은 `importAll` 과 같은 한 곳이다(에디터가 임포트한 것과 `App --import-*` 가 임포트한 것이 같은 판정을 받는다). 범위 밖 원본의 스탬프 줄은 그대로 둔다.
         *          지우면 다음 전체 대조가 그 원본들을 모두 다시 임포트한다. 사슬과 순서 의존은 범위 안 원본끼리만 따진다.
         *          범위 밖에서 어긋난 것(규칙 파일만 고친 다른 원본 등)은 보정하지 않는다. 그 보정은 `App --import-*` 의 전체 대조가 한다.
         *          작업 시스템(@p pTaskManager, `importAll` 과 같음)을 부르는 쪽이 넘기므로 에디터 스레드에서도 워커에서도 부를 수 있다.
         *          DDC(@p derivedDataCache)는 `importAll` 과 같이 쓴다. 원본 `.meta` 의 산출물 표도 `importAll` 과 같이 대기 줄로 모은다.
         * @param pControl 취소 · 진행(빌림). nullptr 이면 끝까지 돈다.
         */
        [[nodiscard]] static AssetImportSummary importSources( const AbsolutePath& contentRoot, const IAssetSourceImporter& importer, const vector<string>& listAssetPath,
                                                               TaskSubsystem* pTaskManager, const DerivedDataCache& derivedDataCache, const AssetImportControl* pControl = nullptr );

        /**
         * @brief 핫 리로드 묶음의 @p listEntry 원본을 한 번에 임포트하고(`importSources`) 항목마다 결과를 적습니다. 문제는 오류로 남깁니다. 워커에서 불린다.
         * @details 원본이 든 루트(`Content/` · 작업 도메인)마다 한 번 돈다. DDC 설정을 읽지 못하면 오류를 남기고 처리한 것으로 적는다(다시 읽을 결과가 없다).
         */
        static void importChangedSources( AssetSourceBatch& batch, const vector<AssetSourceBatchEntry>& listEntry, const IAssetSourceImporter& importer );

        /**
         * @brief 원본 id @p path 가 원본 폴더 @p rawFolderName 아래의 파일인지입니다. 원본 도메인 줄은 `raw/…`(작업 도메인 사본은 `scratch/raw/…`), 팩 포함 줄(음성)은 콘텐츠 id 를 받는다.
         * @details 폴더 이름은 원본 도메인을 뗀 콘텐츠 쪽 자리에서 찾는다(`AssetIdentityRules::findImportSourceContentID`).
         */
        [[nodiscard]] static bool isUnderSourceFolder( string_view path, string_view rawFolderName );
        /**
         * @brief 원본 id 를 결과 id 로 바꿉니다(`raw/<x>/<rawFolder>/<y>.<ext>` → `<x>/<rawFolder>/<y><importedExtension>`, 팩 포함 줄은 `<x>/voice/a.wav` → `<x>/voice/a<ext>`).
         * @details 결과는 원본과 같은 콘텐츠 경로다. 원본 폴더 이름은 경로 구간 경계에서만 찾고(`my_textures_backup` 은 아니다),
         *          원본 도메인이 맞지 않거나 폴더가 없으면 빈 문자열을 반환한다.
         */
        static string makeImportedPath( string_view sourceID, string_view rawFolderName, string_view importedExtension );
        /** @brief `makeImportedPath` 의 디스크 경로 판입니다(`Content/<x>/raw/textures/a.png` → `Content/<x>/resource/textures/a.dds`). 원본이 @p rawFolderName 아래가 아니면 빈 경로다. */
        static AbsolutePath makeImportedPath( const AbsolutePath& contentRoot, const AbsolutePath& rawPath, string_view rawFolderName, string_view importedExtension );

        /** @brief 원본 하나의 자리입니다(`findSourcePath`). 결과는 `Content/` 의 `<_domainFolder>/<폴더>/<_relativePath>` 근처에 놓인다. */
        struct AssetSourcePath
        {
            AbsolutePath _contentRoot;  ///< 에셋 id 의 뿌리(`AssetPaths::joinContentPath` 에 넘긴다)
            string       _domainFolder; ///< 원본 폴더 앞의 콘텐츠 id(`common` · `game/x` · 작업 도메인 사본은 `scratch/x`)
            string       _relativePath; ///< 원본 폴더 아래 상대 경로

            /** @brief 결과 쪽 도메인 폴더(`Content/<x>/resource`, 작업 도메인 사본은 `<실행 뿌리>/scratch/<x>`)입니다. */
            [[nodiscard]] AbsolutePath makeOutputDomainFolder() const;
            /** @brief 원본 쪽 도메인 폴더(`Content/<x>/raw`, 작업 도메인 사본은 `<실행 뿌리>/scratch/raw/<x>`)입니다. 모델이 꺼낸 이미지 원본이 여기 있다. */
            [[nodiscard]] AbsolutePath makeSourceDomainFolder() const;
        };
        /**
         * @brief 콘텐츠 루트 @p contentRoot 기준 원본 @p sourcePath 를 나눕니다(`AssetPaths::toContentAssetID` 로 id 를 얻고 원본 폴더 @p folderName 구간에서 가른다).
         * @details 뿌리 셋 밖이거나 @p folderName 구간이 없으면 없음이다. 원본 ↔ 결과 자리의 id 계산은 `AssetIdentityRules` 다.
         */
        [[nodiscard]] static optional<AssetSourcePath> findSourcePath( const AbsolutePath& contentRoot, const AbsolutePath& sourcePath, string_view folderName );
        /**
         * @brief 원본 @p sourcePath 가 모델 임포트가 꺼낸 이미지면 true 입니다 — 곁 `.meta` 의 GUID 가 제 경로에서 만든 값(`AssetGUID::fromName( 에셋 id )`)이다. 파일이 없고 `.meta` 만 있어도 답한다.
         * @details 꺼낸 이미지는 손 텍스처와 같은 폴더에 놓일 수 있어 폴더로 가르지 않는다. 사람이 만들거나 옮기거나 복사한 파일의 GUID 는 이 값과 달라 손 에셋으로 남는다 —
         *          임포트가 덮거나 지우지 않는다.
         */
        [[nodiscard]] static bool isExtractedSource( const AbsolutePath& sourcePath );
        /**
         * @brief 원본 트리의 @p sourcePath 에 꺼낸 이미지 @p bytes 를 두면 다른 이미지를 덮거나 그 산출물 자리를 다투면 true 입니다. 원본 트리 밖이면 false 입니다.
         * @details 바이트가 다른 파일, 파일을 저장소 밖에 둔 손 원본(제 GUID 의 `.meta` 만 있다), 확장자만 다른 원본(`bark.tga` 도 `bark.dds` 가 된다)이 그렇다.
         *          이미지를 꺼내는 두 길(임포터 · DDC 되살리기)이 쓰기 전에 이 함수로 묻는다.
         */
        [[nodiscard]] static bool isExtractedSourceTaken( const AbsolutePath& contentRoot, const AbsolutePath& sourcePath, string_view bytes );

        /**
         * @brief 파일 바이트 그대로 계산한 FNV-1a 64 해시입니다(`ContentHash::computeFile` — 크기 · 쓰기 시각이 그대로면 읽지 않는다). 파일이 없거나 비어 있으면 0 입니다.
         * @return 있는데 읽지 못하면(잠금 · 권한) 오류입니다. 0(없음)으로 접으면 없던 입력을 적은 장부와 같아져 어긋남을 놓친다. 부르는 쪽이 그 원본 · 결과를 "읽지 못함" 으로 다룬다.
         */
        [[nodiscard]] static expected<uint64> computeFileHash( const DiskPath& path );
        /**
         * @brief 워커가 원본 `.meta` 를 고쳐 씁니다 — 쓰기 직전에 다시 읽어 @p readText(고칠 글을 만든 바탕) 그대로일 때만 @p text 를 씁니다.
         * @details 에디터 스레드가 그 사이 쓴 서술(임포트 설정 · 이름 바꾸기)을 워커가 옛 바탕으로 덮어 그 편집이 사라지던 자리다. 에디터의 서술 쓰기도 기대 글 비교 쓰기다
         *          (`AssetWriter::replaceText`) — 두 쪽이 서로의 쓰기를 덮지 않는다. 바뀌었으면 쓰지 않고 `Refused` 다(그 편집이 부른 다시 임포트가 다시 맞춘다).
         *          shortcut: 다시 읽기와 바꿔 끼우기 사이(수 µs)는 막지 않는다. 두 프로세스가 같은 서술을 자주 쓰게 되면 파일 잠금으로 바꾼다.
         */
        [[nodiscard]] static AssetWriteResult replaceMetaText( const AbsolutePath& metaPath, string_view readText, string_view text );
        /**
         * @brief 덮어쓰기를 허락받은 파일 @p listTarget(`AssetOverwriteRefusal::_listTarget`)과 그 곁 `.meta` 를 지웁니다. 다시 임포트하면 그 자리는 산출물이 된다.
         * @details 곁 `.meta` 를 남기면 새 산출물이 자기 정체성을 든 손 에셋으로 보여 다시 거절된다. 못 지운 파일은 오류 로그로 남긴다.
         * @return 모두 지웠으면 true 입니다.
         */
        [[nodiscard]] static bool removeOverwriteTargets( const vector<AbsolutePath>& listTarget );

        /**
         * @brief 임포트 기록 파일(산출물 곁의 `import*.stamp`) @p digestPath 에 적힌 (원본, 입력) 짝을 @p outListRecord 에 더합니다. 원본은 장부의 원본 폴더 줄(`< <원본 폴더 id>`) 아래 경로이고,
         *        입력은 적힌 그대로(원본과 같은 뿌리 기준)입니다.
         * @details 머리 줄은 보지 않는다 — 입력 줄(`@ <경로>`)은 머리가 바뀌어도 뜻이 같다. 파일이 없거나 원본 폴더 줄이 없으면 더할 것이 없다.
         */
        static void readRecordedInputs( const AbsolutePath& digestPath, vector<pair<string, string>>& outListRecord );
    };

    /**
     * @class AssetImportInputIndex
     * @brief 임포트 기록(스탬프의 입력 줄)에서 지은 "입력 파일 → 그 입력을 읽는 원본들" 역참조입니다. 감시 임포트가 바뀐 파일로 다시 대조할 원본을 찾는다.
     * @details 임포터마다 곁 파일 규칙을 따로 짜지 않는다 — 원본을 임포트할 때 해시에 섞은 입력(`IAssetSourceImporter::computeSourceHash`)이 기록이고 이 표는 그 기록의 거꾸로다.
     *          언리얼 Asset Registry 의 의존(Dependencies) · Godot 의 `.import` 의존 기록과 같은 자리다. 처음 한 번 트리의 기록 파일을 모두 읽어 짓고(`rebuild`), 임포트가 끝날 때 그 묶음의 기록 파일만 다시 읽는다(`refreshRecord`).
     *          키는 에셋 id(소문자 · `/`)다. 한 스레드(임포트 잡)만 쓴다.
     */
    class AssetImportInputIndex
    {
    public:
        AssetImportInputIndex();

        /** @brief 콘텐츠 루트(@p assetPaths)와 작업 도메인의 기록 파일을 모두 읽어 표를 새로 짓습니다. 훑기를 끝까지 못 했으면(@p stopToken 포함) false 이고 표는 지은 데까지입니다. */
        [[nodiscard]] bool rebuild( const AssetPaths& assetPaths, const StopToken& stopToken );
        /** @brief 기록 파일 @p digestPath 하나를 다시 읽어 그 파일의 짝을 바꿉니다. 원본 폴더는 장부가 든 줄로 안다. 없어진 파일이면 그 짝을 지웁니다. */
        void refreshRecord( const AbsolutePath& digestPath );
        /**
         * @brief 에셋 id @p assetPath 를 입력으로 적은 원본들을 @p outListSource 에 더합니다(자기 자신은 넣지 않는다).
         * @details 경로로 적힌 입력과, 그 파일의 정체성(프로세스 색인 `AssetIndex` — 워커에서도 읽는다)으로 적힌 입력(`guid:<32자>`)을 함께 찾는다. 옮긴 에셋도 GUID 가 같아 찾는다.
         */
        void findDependents( string_view assetPath, vector<string>& outListSource ) const;
        /** @brief `rebuild` 를 한 번 마쳤으면 true 입니다. */
        bool isBuilt() const { return _bBuilt != SW_FALSE; }

    private:
        /** @brief 기록 파일 @p recordKey 의 짝을 역참조에서 빼고 지웁니다. */
        void removeRecord( const string& recordKey );
        /** @brief 입력 열쇠 @p inputKey(소문자 경로 · GUID 참조 글)의 원본들을 겹치지 않게 더합니다. */
        void appendDependents( const string& inputKey, vector<string>& outListSource ) const;

    private:
        unordered_map<string, vector<pair<string, string>>> _mapFileRecord; ///< 기록 파일(소문자 디스크 경로) → (원본, 입력) 짝
        unordered_map<string, vector<string>>               _mapDependent;  ///< 입력(에셋 id) → 원본들(에셋 id)
        uint8                                               _bBuilt   : 1;
        [[maybe_unused]] uint8                              _reserved : 7;
    };
} // namespace sw::editor
