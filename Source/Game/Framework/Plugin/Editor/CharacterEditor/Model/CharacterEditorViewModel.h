/**
 * @file CharacterEditorViewModel.h
 * @brief 캐릭터 편집 창의 모델 — 팩 데이터 경로, 소켓 파일 읽기 · 저장, 스켈레톤(읽기 전용 본 트리), 외형 데이터 · 프리셋 · 데이터 프리셋 내보내기, 고른 소켓 · 클립, 규칙 설명 풀이. ImGui 와 미리보기 씬을 모릅니다.
 * @details 패널(`CharacterEditorPanel`)은 그리기와 미리보기 씬 동기화만 하고, 상태와 명령은 모두 이것이 든다 — 인스펙터의 `Model/` 과 같은 선이다(언리얼의 에셋 편집기 툴킷이
 *          `FAssetEditorToolkit`(화면)과 편집 대상 객체(데이터)를 나누는 것과 같다). 결과는 상태 줄(`getStatus`)에 남기고, 실패 이유를 화면이 따로 만들지 않는다.
 *          편집 모델(`SocketEditModel` · `AppearanceEditModel` · 몸 데이터)의 편집 기록은 그 모델 안에 있다. 본 비율 · 레퍼런스 포즈 바꾸기는 스켈레톤 변형(`SkeletonVariant::_listBoneOverride`)이 정본이다.
 */
#pragma once
#include "Core/Base/Constants.h"
#include "Core/Base/ReadResult.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/StructRows.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/String/fixed_string.h"

#include "Editor/Base/Asset/AssetWriter.h"
#include "Editor/Base/Workspace/Asset/EditorDocumentModel.h"

#include "Engine/Animation/Skeletal/Skeleton.h"
#include "Engine/Data/Asset/Cache/SharedAssetRef.h"

#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/AppearanceEditModel.h"
#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/BodyDataEditModel.h"
#include "Game/Framework/Plugin/Editor/CharacterEditor/Model/SocketEditModel.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/Catalog/AppearanceDatabase.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/ResolvedAppearance.h"
#include "Game/Framework/Runtime/Gameplay/Appearance/UserAppearancePresetStore.h"
#include "Game/Framework/Runtime/Gameplay/Inventory/Item/ItemCatalog.h"

// 피팅 결과(`FitResult`)를 창에 보일 표로 요약합니다 — 부품별 잘린 면 비율 · 조임 강도, 관통 점 수 · 깊이. 보기 전용이며 ImGui 와 씬을 모릅니다. 피팅은 몸 메시와 부품 형상(`AppearanceGeometry`)이 있어야 풀 수 있다. 이 요약은 푼 결과를 받아 읽기만 하므로, 풀어서 넘기는 일(슬라이더를 놓을 때 한 번 계산)은 미리보기 씬이 붙은 뒤의 일이다. 보정 조각 작성은 이 창의 범위 밖이다(설계 문서 "결정과 위험").
namespace sw
{
    struct FitResult;

    struct LocalStoreCompletion;

    class SocketSet;

    template <typename TAsset>
    class AssetReloadWatch;
} // namespace sw

namespace sw::editor
{
    struct CharacterEditorPackData;

    /**
     * @brief 몸 데이터 파일의 종류마다 한 줄입니다. 값은 외형 폴더 아래 파일 이름이고, 비면 몸 부품이 정하는 파일이다(`CharacterEditorViewModel::openBodyData` 가 받는다).
     * @details 고르는 쪽은 멤버를 가리킨다(`getModel( &CharacterBodyDataFileNames::_pVisuals )`). 종류를 더할 때 고치는 곳은 멤버 한 줄이다 — 미저장 판정 · 저장 · 버리기 · 열기는 줄을 모두 돈다.
     */
    struct CharacterBodyDataFileNames
    {
        const utf8* _pShapes{ nullptr };                                 ///< 몸 부품의 채널 매핑(`*.bodyshape.xml`)
        const utf8* _pProfiles{ AppearanceDatabase::kBodyProfilesFile }; ///< 지글 · 주름 · 체액
        const utf8* _pVisuals{ AppearanceDatabase::kItemVisualsFile };   ///< 구간 별칭 · 묶음 · 염색 여부
    };

    /** @brief 캐릭터 편집 창의 문서(소켓 파일)를 읽은 새 값입니다(`CharacterEditorViewModel::readDocument`). */
    struct CharacterSocketDocument
    {
        SocketSet                   _sockets{};
        optional<AssetReadBaseline> _baseline{}; ///< 읽은 디스크 파일과 읽기 앞에 잰 내용. 새 문서(`Missing`)면 비었다
    };

    /**
     * @class CharacterEditorViewModel
     * @brief 캐릭터 편집 창의 상태와 명령입니다. 파일 머리말 참고.
     */
    class CharacterEditorViewModel final : public EditorDocumentModel<CharacterSocketDocument>
    {
    public:
        /** @brief 피팅 요약 전체입니다. */
        struct FitCheckSummary
        {
            /** @brief 부품 하나의 요약입니다. */
            struct PartSummary
            {
                hashed_string _name{};
                uint32        _triangleCount{ 0 };
                uint32        _cutTriangleCount{ 0 };
                uint32        _movedVertexCount{ 0 }; ///< 델타가 0 이 아닌 정점 수
                float32       _maxDelta{ 0.0f };      ///< 가장 크게 움직인 정점의 거리(조임 강도의 상한)
                float32       _cutRatio{ 0.0f };      ///< 잘린 면 / 전체 면
            };

            /** @brief 단단함끼리의 관통 하나입니다. 부품 이름으로 풀어 둔다. */
            struct PenetrationSummary
            {
                hashed_string  _partA{};
                hashed_string  _partB{};
                uint32         _vertexCount{ 0 };
                float32        _maxDepth{ 0.0f };
                vector<float3> _listPoint{}; ///< 파고든 정점의 바인드 공간 위치(앞쪽 일부) — 뷰포트에 점으로 찍는다
            };

            vector<PartSummary>        _listPart{};
            vector<PenetrationSummary> _listPenetration{};
            vector<string>             _listMessage{};
            uint32                     _penetrationVertexCount{ 0 }; ///< 모든 관통의 점 수 합
            float32                    _maxPenetrationDepth{ 0.0f };

            /** @brief 관통이 하나라도 있으면 true 입니다. */
            bool hasPenetration() const { return _listPenetration.empty() == false; }
        };

        /**
         * @struct Paths
         * @brief 창의 입력칸이 그대로 고치는 경로 · 이름입니다. 팩 데이터(`CharacterEditorPackData`)가 채우고 사람이 바꿀 수 있습니다.
         */
        struct Paths
        {
            string _socketPath; ///< 문서인 소켓 파일(`*.sockets.xml`, 에셋 id)
            string _skeletonPath;
            string _itemsPath;
            string _appearanceFolder;
            string _animationSet; ///< 미리보기 몸 애니메이터의 셋(팩 데이터의 `animationSet`)
            string _rigPath;      ///< 미리보기 몸에 얹어 볼 제약 리그(팩 데이터의 선택 칸 `rig`, 비면 리그 단추가 없다)
            string _presetName;   ///< 사용자 프리셋 이름 — 목록에서 찾는 키라 길이 상한이 없다
            string _exportFolder; ///< 데이터 프리셋을 쓸 폴더(에셋 id). 기본은 외형 폴더의 `presets/`
            string _exportID;     ///< 데이터 프리셋 id — 씬의 컴포넌트가 가리키는 이름
        };

        /** @brief 활성 게임 팩의 캐릭터 편집 데이터를 읽은 결과입니다. 팩이 바뀌면 통째로 바뀐다. 경로 칸은 사람이 고치므로 `Paths` 에 따로 둔다. */
        struct ActivePack
        {
            string               _root{};            ///< 읽은 팩 루트 — 활성 팩과 다르면 다시 읽는다
            string               _dataPath{};        ///< 그 팩의 캐릭터 편집 데이터 파일
            string               _message{};         ///< `Invalid` 의 이유
            hashed_string        _previewPresetID{}; ///< 미리보기 몸 프리셋(선택에 기준 프리셋이 없을 때)
            hashed_string        _wipeEvent{};       ///< 미리보기 몸 닦기 이벤트(비면 닦지 않는다)
            optional<ReadResult> _result{};          ///< 아직 읽지 않았으면 비었다

            /** @brief 팩 @p packRoot 의 데이터를 읽습니다. `_result` 가 `Read` 일 때만 @p outData 에 뜻이 있다. */
            static ActivePack read( const string& packRoot, CharacterEditorPackData& outData );
        };

        /** @brief 위젯 · 기즈모를 끄는 중인지 읽는 함수입니다. 모델 다섯이 같은 형식을 쓴다(`EditorDocumentState::InteractionDelegate`). */
        using InteractionDelegate = SocketEditModel::InteractionDelegate;

        /**
         * @class BodyDataFiles
         * @brief 몸 데이터 파일(`CharacterBodyDataFileNames` 의 줄)마다의 편집 모델입니다. 모든 파일에 하는 일은 이 형식이 줄을 돈다.
         */
        class BodyDataFiles
        {
        public:
            BodyDataFiles( CommandStack& stack, const InteractionDelegate& readInteraction );

            /** @brief 종류 @p pFileName(`&CharacterBodyDataFileNames::_pShapes`)의 편집 모델입니다. */
            BodyDataEditModel& getModel( const utf8* CharacterBodyDataFileNames::* pFileName );
            bool               isUnsaved() const;
            /** @brief 파일마다 마지막으로 글을 다시 쓰는 데 걸린 시간 가운데 가장 큰 것(마이크로초)입니다(`BodyDataEditModel::getLastSerializeMicros`). */
            uint32 getMaxSerializeMicros() const;
            /** @brief 쥔 끄는 구간을 위젯을 놓았으면 한 단계로 올립니다. */
            void flushEdits();
            /**
             * @brief 파일을 모두 엽니다 — 몸 부품의 파일은 @p bodyPartAsset, 나머지는 외형 폴더 @p appearanceFolder 아래입니다. 빈 경로는 닫고, 고친 파일은 다시 읽지 않습니다.
             * @details 못 연 파일이 있으면 까닭을 @p outStatus 에 남긴다. 같은 에셋 id 로 다시 부르면 아무것도 하지 않는다(창이 그리기마다 부른다).
             */
            void open( string_view bodyPartAsset, string_view appearanceFolder, AssetWriter& writer, string& outStatus );
            /** @brief 고친 파일을 모두 씁니다. 못 쓴 파일이 있으면 그 까닭입니다. 외형 폴더의 파일을 하나라도 썼으면 @p outbAppearanceDataWritten 이 true 다(실패해도 채운다). */
            [[nodiscard]] expected<void, string> save( AssetWriter& writer, bool& outbAppearanceDataWritten );
            /** @brief 미저장 파일의 디스크 경로를 @p outListPath 뒤에 붙입니다. */
            void collectFilesToSave( vector<string>& outListPath ) const;
            /** @brief 파일을 모두 마지막으로 읽거나 저장한 글로 돌립니다. */
            void revertToSaved();
            /** @brief 열기에 실패한 파일을 잊습니다 — 다음 `open` 이 다시 연다. */
            void clearFailedFiles();

        private:
            /** @brief 파일 하나의 편집 모델과 그것이 연 에셋입니다. */
            struct File
            {
                BodyDataEditModel _model;
                string            _openedAsset; ///< 마지막으로 열었거나 열기에 실패한 에셋 id — 같은 id 로 다시 불리면 아무것도 하지 않는다

                File( CommandStack& stack, const InteractionDelegate& readInteraction );
                /** @brief 에셋 id @p assetPath 의 파일을 엽니다(비면 닫는다). */
                void open( string_view assetPath, AssetWriter& writer, string& outStatus );
            };

            using FileRows = StructRows<CharacterBodyDataFileNames, const utf8*>;

        private:
            unique_ptr<File> _arrFile[FileRows::kCount]; ///< 줄 순서. 모델은 창 스택의 되돌리기 단계가 가리켜 옮기지 않는다
        };

        /**
         * @brief @p writer 는 패널 문서의 쓰기 문(`EditorDocumentPanelBase::getAssetWriter`), @p stack 은 패널 문서의 스택(`getDocumentCommandStack`)이다. 둘 다 모델보다 오래 산다.
         * @details 파일 여럿(소켓 · 몸 데이터 셋 · 외형)의 편집이 창 스택 하나에 오른다(Ctrl+Z · History 창이 순서대로 되돌린다). 저장 지점은 파일마다 둔다.
         *          언리얼 에셋 편집기는 트랜잭션 버퍼 하나에 패키지마다 dirty 를, Godot 은 history 마다 저장 지점을 둔다. 창 스택의 판 번호로는 파일을 가를 수 없어 파일마다 판정한다(`isUnsaved`).
         *          @p readInteraction 은 위젯 · 기즈모를 끄는 중인지 읽는 창의 함수다(모델 다섯이 함께 쓴다). 끄는 동안의 편집은 모델마다 한 단계로 쥐었다가 `flushEdits` 가 올린다.
         */
        CharacterEditorViewModel( AssetWriter& writer, CommandStack& stack, const InteractionDelegate& readInteraction );
        ~CharacterEditorViewModel();
        CharacterEditorViewModel( const CharacterEditorViewModel& )            = delete;
        CharacterEditorViewModel& operator=( const CharacterEditorViewModel& ) = delete;

        // ------------------------------------------------------------------------------
        // 팩 데이터와 종류 표
        // ------------------------------------------------------------------------------
        /**
         * @brief 활성 게임 팩의 캐릭터 편집 데이터(`CharacterEditorPackData`)를 경로 칸에 채웁니다. 활성 팩이 바뀌었을 때만 다시 읽습니다.
         * @details 팩에 파일이 없으면 `Missing`, 못 읽으면 `Invalid` 이고, 창은 탭 대신 그 상태를 보인다(다른 게임의 경로로 대체하지 않는다).
         */
        void              ensurePackData();
        const ActivePack& getPack() const { return _pack; }
        /** @brief 엔진 기본 소켓 종류 표를 한 번 읽어 소켓 모델에 겁니다. */
        void ensureTypeTable();

        // ------------------------------------------------------------------------------
        // 문서(소켓 파일)
        // ------------------------------------------------------------------------------
        // 문서(소켓 파일) 열기는 기반의 `loadDocument( path )` 다. 새 표에 읽어 다 읽었을 때만 소켓 표 · 경로 칸 · 고름을 바꾸므로, 읽지 못하면 열린 문서가 그대로다.
        /** @brief 연 소켓 파일 @p openPath(패널 기반의 열린 경로)를 디스크에서 다시 읽습니다(외부 변경 반영). 파일이 없거나 읽지 못하면 false 이고 열린 표는 그대로입니다. */
        [[nodiscard]] bool reloadSocketFile( string_view openPath );
        /** @brief 소켓 파일 @p assetPath 를 작업 공간 포커스로 넘깁니다. 창의 다음 그리기가 문서 바꾸기 길(미저장 확인 · 열린 경로는 패널 기반)로 연다. */
        static void focusSocketFile( string_view assetPath );
        /**
         * @brief 연 소켓 파일 @p openPath(패널 기반의 열린 경로 — 다른 이름 저장을 따라간다)가 디스크에서 바뀌었는지 봅니다. 공유 캐시가 소켓을 다시 읽었고 그 파일이 읽은(쓴) 때의 내용과 다를 때다(우리 저장은 같은 내용이다).
         *        고치지 않은 모델은 바로 다시 읽습니다.
         * @details 고친 것이 있으면 버릴지 사람이 정한다(`hasExternalChange` 를 보고 화면이 단추를 낸다) — 말없이 덮지 않는다.
         */
        void pollExternalChange( string_view openPath );
        /** @brief 고친 것이 있는 채로 소켓 파일이 디스크에서 바뀌었으면 true 입니다. */
        bool hasExternalChange() const { return _bExternalChange; }
        /**
         * @brief 이 문서가 여는 파일(소켓 · 몸 데이터 셋) 가운데 미저장이 있으면 true 입니다.
         * @details 패널의 미저장 표시 · 닫기 확인 · 모두 저장이 이 하나를 본다 — 몸 데이터가 빠져 있어 창을 닫으면 몸 편집이 조용히 사라졌다(감사 G-12).
         *          외형 선택은 파일이 아니라 사용자 프리셋 저장소에 쓰므로 여기에 들지 않는다(프리셋 저장 단추가 따로 표시한다).
         */
        bool isUnsaved() const { return _sockets.isUnsaved() || _bodyData.isUnsaved(); }
        /**
         * @brief 미저장인 파일(`isUnsaved` 의 목록)을 씁니다. 하나라도 못 쓰면(연 뒤 밖에서 바뀐 파일의 첫 저장 포함 — `AssetWriter`) false 이고 까닭은 상태 줄에 남습니다.
         * @details 소켓 파일은 문서라 다른 이름 저장의 자리 확인과 열린 경로 옮기기를 패널 기반이 한다(`EditorDocumentPanel::getSaveAssetPath`).
         */
        [[nodiscard]] bool saveFiles( AssetWriter& writer );
        /** @brief `saveFiles` 가 쓸 파일입니다(소켓은 에셋 id, 몸 데이터는 디스크 경로). */
        void collectFilesToSave( vector<string>& outListAssetID ) const;
        /** @brief 소켓과 몸 데이터 셋을 마지막으로 읽거나 저장한 상태로 돌립니다. 외형 선택은 파일 문서가 아니라 건드리지 않습니다. */
        void revert();
        /** @brief 소켓 표와 경로 칸을 비웁니다("New"). 새 문서라 저장할 자리를 칸에 새로 적어야 하고, 연 문서가 아닌 자리면 없는 자리에만 만든다. */
        void clearSockets();
        /** @brief 소켓 표를 고쳤으면 true 입니다 — 저장이 소켓 파일을 쓴다(패널의 `getSaveAssetPath` 가 경로 칸을 내놓는다). */
        bool isSocketsUnsaved() const { return _sockets.isUnsaved(); }
        /** @brief 에셋 옮기기를 따라 소켓 경로 칸을 @p oldPath 에서 @p newPath 로 바꿉니다(`EditorDocumentPanel::onAssetMoved`). 열린 경로는 기반이 옮긴다. */
        void moveSocketFile( string_view oldPath, string_view newPath );
        /** @brief 스켈레톤을 읽고 소켓 모델에 본 이름을 겁니다(소켓 부모 본 검증). 못 읽으면 앞 스켈레톤을 그대로 두고 상태 줄에 남깁니다. */
        void            loadSkeleton();
        const Skeleton& getSkeleton() const { return _skeleton; }

        // ------------------------------------------------------------------------------
        // 소켓 편집 명령 — 성공하면 고른 소켓을 결과로 옮긴다
        // ------------------------------------------------------------------------------
        void addSocket( const hashed_string& name );
        void renameSocket( const hashed_string& name, const hashed_string& newName );
        void mirrorSocket( const hashed_string& name );
        void removeSocket( const hashed_string& name );

        // ------------------------------------------------------------------------------
        // 외형 데이터 · 프리셋
        // ------------------------------------------------------------------------------
        /** @brief 아이템 파일과 외형 폴더를 읽습니다. 실패하면 외형 데이터가 없는 상태입니다. */
        void loadAppearanceData();
        bool isDatabaseLoaded() const { return _bDatabaseLoaded; }
        /**
         * @brief 사용자 프리셋 슬롯(`CharacterEditorStoreSubsystem::kPresetSlot`)을 읽기 시작합니다. 결과는 끝나면 목록 · 상태 줄에 온다.
         * @details 프리셋은 사용자 데이터라 콘텐츠 트리가 아니라 에디터 쪽 로컬 저장소(`CharacterEditorStoreSubsystem`)의 슬롯에 둔다.
         */
        void loadPresets();
        /** @brief 지금 선택을 이름(`_presetName`)으로 넣은 프리셋 목록을 슬롯에 쓰기 시작합니다. 아직 읽지 않은 슬롯이면 먼저 읽는다. 쓰기가 끝나야 목록과 "저장된 상태" 가 바뀐다(실패하면 그대로). */
        void savePreset();
        /** @brief 목록의 프리셋 @p name 을 선택으로 읽고 이름 칸에 둡니다. */
        void applyPreset( string_view name );
        /** @brief 이름 칸의 프리셋에 썸네일을 붙일 수 있으면 true 입니다. 프리셋을 먼저 저장해야 하고, 앞 저장이 끝나야 한다. 아니면 까닭을 남깁니다. */
        [[nodiscard]] bool validateThumbnailTarget();
        /** @brief 미리보기 그림 @p pngBytes 를 프리셋 @p presetName 의 썸네일 슬롯에 쓰고, 끝나면 그 슬롯을 프리셋에 걸어 목록을 다시 씁니다. */
        void attachThumbnail( string_view presetName, vector<uint8> pngBytes );
        /**
         * @brief 지금 선택을 데이터 프리셋 에셋(`<폴더>/<id>.appearance.xml`)으로 쓰고, 이 창과 실행 중인 게임의 외형 데이터에 올립니다. 내보냈으면 true 입니다.
         * @details 씬의 `CharacterAppearanceComponent` 가 그 id 를 가리키면 조립한다(언리얼 · 유니티의 프리셋 에셋). 세이브 형식(프리셋 파일)과 다른 길이다.
         */
        [[nodiscard]] bool exportDataPreset();
        /** @brief 기준 프리셋이 없으면 팩 데이터의 미리보기 몸 프리셋을 기준으로 둔 선택입니다(데이터가 정한 몸 — 코드에 몸을 두지 않는다). */
        AppearanceSelection makePreviewSelection() const;
        /** @brief @p selection 의 꾸미기 스키마입니다. 선택의 것, 없으면 기준 프리셋(없으면 미리보기 몸 프리셋)의 것이며 데이터가 없으면 nullptr 입니다. */
        const CustomizationSchemaDef* findCustomizationSchema( const AppearanceSelection& selection ) const;
        /** @brief 기준 프리셋이 외형 데이터에 있으면 true 입니다(규칙 설명은 기준 프리셋이 시드다). */
        bool hasBasePresetInData() const;
        /**
         * @brief 규칙 설명을 지금 선택으로 풉니다. 해석기는 경고를 로그로 남기므로 선택 · 데이터가 바뀔 때만 다시 푼다.
         * @details 결과는 `getResolvedPreview` · `getResolvedReport` 로 읽는다.
         */
        void                             refreshResolvedPreview();
        const ResolvedAppearance&        getResolvedPreview() const { return _preview; }
        const AppearanceSelectionReport& getResolvedReport() const { return _previewReport; }
        /** @brief 선택에서 아이템을 낀 칸의 수입니다. */
        uint32 countEquippedSlots() const;

        // ------------------------------------------------------------------------------
        // 피팅 결과 · 클립
        // ------------------------------------------------------------------------------
        /** @brief 푼 피팅 결과를 확인 표시에 올립니다. 풀어서 넘기는 쪽(미리보기 씬, 슬라이더를 놓을 때 한 번)이 부릅니다. */
        void                   setFitResult( const FitResult& result );
        bool                   hasFit() const { return _bHasFit; }
        const FitCheckSummary& getFit() const { return _fit; }
        /** @brief 팩 데이터의 셋에 든 클립 이름(이름순)입니다. 처음 부를 때 셋을 읽습니다. 읽지 못하면 빕니다. */
        const vector<hashed_string>& getOrCreateClipNames();

        // ------------------------------------------------------------------------------
        // 고른 것 · 상태 줄 · 모델
        // ------------------------------------------------------------------------------
        /** @brief 고른 소켓입니다. 비지 않았으면 미리보기 기즈모가 이 소켓에 놓인다. */
        const hashed_string& getSelectedSocket() const { return _selectedSocket; }
        void                 selectSocket( const hashed_string& name ) { _selectedSocket = name; }
        const hashed_string& getSelectedClip() const { return _selectedClip; }
        void                 selectClip( const hashed_string& name ) { _selectedClip = name; }

        // 상태 줄은 기반의 `getStatus` 입니다. 비면 보일 것이 없습니다.
        void setStatus( string_view status ) { _status = string{ status }; }
        void clearStatus() { _status.clear(); }
        /** @brief 모델 편집 결과를 상태 줄에 보입니다. 실패하면 이유를 적고, 성공하면(값이 같아 그대로여도) 줄을 비웁니다. */
        void reportEdit( const expected<void>& result );

        Paths&                           getMutablePaths() { return _paths; }
        const Paths&                     getPaths() const { return _paths; }
        SocketEditModel&                 getSocketModel() { return _sockets; }
        AppearanceEditModel&             getAppearanceModel() { return _appearance; }
        AppearanceDatabase&              getDatabase() { return _database; }
        const UserAppearancePresetStore& getPresetStore() const { return _presetStore; }

        // --- 몸 데이터 파일(채널 매핑 · 몸 프로필 · 구간 별칭) ---
        BodyDataFiles& getBodyData() { return _bodyData; }
        /**
         * @brief 몸 데이터 파일을 엽니다 — 몸 부품의 채널 매핑 @p bodyShapesAsset(에셋 id, 비면 닫는다)과 외형 폴더의 `*.bodyprofiles.xml` · `*.itemvisuals.xml`. 고친 파일은 다시 읽지 않습니다.
         * @details 못 연 파일은 상태 줄에 까닭을 남긴다(그 줄의 편집 칸은 비활성). 이름 형식 그대로 받는다(빈 이름은 닫는다).
         */
        void openBodyData( const hashed_string& bodyShapesAsset );
        /** @brief 고친 몸 데이터 파일을 쓰고 외형 데이터를 다시 읽습니다(미리보기 몸이 새 값으로 다시 입는다). 하나라도 못 쓰면 false 이고 상태 줄에 까닭이 있다. */
        [[nodiscard]] bool saveBodyData( AssetWriter& writer );

        /** @brief 편집 모델들의 쥔 끄는 구간을 위젯 · 기즈모를 놓았으면 한 단계로 올립니다. 창이 그리기마다 부른다. */
        void flushEdits();

    private:
        /** @brief 슬롯에 쓰는 중인 프리셋 목록입니다. 쓰기가 끝나면 목록이 `_presetStore` 가 된다. */
        struct StagedPresetWrite
        {
            /** @brief 목록에 넣은 외형 선택입니다. 쓰기가 끝나면 "저장된 상태" 다. */
            struct SavedSelection
            {
                AppearanceSelection _selection{};
                uint64              _editStep{ 0 }; ///< 맡길 때 외형 모델의 편집 단계(`AppearanceEditModel::getEditStep`) — 저장 지점이 된다
            };

            UserAppearancePresetStore _store{};
            optional<SavedSelection>  _savedSelection{}; ///< 썸네일만 거는 쓰기면 비었다
        };

        /** @brief 슬롯에 쓰는 중인 썸네일입니다. 쓰기가 끝나면 그 슬롯을 프리셋에 건다. */
        struct StagedThumbnail
        {
            string _presetName{};
            string _slot{};
        };

    private:
        /** @brief @p path 의 소켓 파일을 새 표에 읽습니다. 빈 경로 · 디스크에 없는 파일은 새 문서(`Missing`)이고, 읽지 못하면 `Invalid` 입니다. */
        expected<ReadResult, string> readDocument( string_view path, CharacterSocketDocument& outStaged, string& outStatus ) const override;
        /** @brief 읽은 표를 넘겨받고 경로 칸 · 연 파일을 @p path 로 맞추며 고른 소켓 · 외부 변경 표시를 비웁니다. */
        void applyDocument( string_view path, CharacterSocketDocument&& staged, ReadResult result ) noexcept override;
        /** @brief 애니메이션 셋의 클립 이름을 모읍니다. */
        void loadClipNames();
        /** @brief 에디터 쪽 로컬 저장소입니다. 없으면 까닭을 상태 줄에 남기고 nullptr 입니다. */
        class CharacterEditorStoreSubsystem* findLocalStore();
        /** @brief @p staged 를 프리셋 슬롯에 쓰기 시작합니다. 끝나면 `onPresetsWritten` 이 반영한다. */
        void submitPresetWrite( StagedPresetWrite staged );
        /** @brief 지금 선택을 이름 칸의 프리셋으로 넣은 목록을 쓰기 시작합니다. 목록을 읽은 뒤에만 부릅니다. */
        void writeSelectionAsPreset();
        void onPresetsRead( const LocalStoreCompletion& completion );
        void onPresetsWritten( const LocalStoreCompletion& completion );
        void onThumbnailWritten( const LocalStoreCompletion& completion );
        /** @brief 프리셋 슬롯 읽기 · 쓰기가 아직 끝나지 않았으면 true 입니다. */
        bool isPresetRequestPending() const { return _presetRequest.isActive() || _thumbnailRequest.isActive(); }

    private:
        SocketEditModel                         _sockets;
        Skeleton                                _skeleton; ///< 읽은 스켈레톤(읽기 전용 — 본 트리와 소켓 부모 검증)
        AppearanceEditModel                     _appearance;
        BodyDataFiles                           _bodyData;
        unique_ptr<AssetReloadWatch<SocketSet>> _pReloadWatch; ///< 소켓 셋이 다시 읽혔는지 본다(`pollExternalChange`)
        FitCheckSummary                         _fit;
        SharedAssetRef<ItemCatalog>             _pItems; ///< 공유 캐시의 한 벌(게임이 쥔 아이템 카탈로그와 같은 객체)
        AppearanceDatabase                      _database;
        UserAppearancePresetStore               _presetStore;
        StagedPresetWrite                       _stagedPresets;    ///< `_presetRequest` 가 쓰는 중인 것
        StagedThumbnail                         _stagedThumbnail;  ///< `_thumbnailRequest` 가 쓰는 중인 것
        AssetWriter&                            _writer;           ///< 소켓 · 몸 데이터 파일을 읽은(쓴) 때의 내용(패널 문서의 쓰기 문)
        Subscription                            _presetRequest;    ///< 프리셋 슬롯 읽기 · 쓰기(하나씩)
        Subscription                            _thumbnailRequest; ///< 썸네일 슬롯 쓰기
        Paths                                   _paths;
        hashed_string                           _selectedSocket;
        vector<hashed_string>                   _listClipName;  ///< 애니메이션 셋의 클립 이름들(콤보 목록, 이름순)
        hashed_string                           _selectedClip;  ///< 콤보에서 고른 클립
        ResolvedAppearance                      _preview;       ///< 입혀 본 결과(규칙 설명). 선택이 바뀔 때만 다시 푼다
        AppearanceSelectionReport               _previewReport; ///< `_preview` 와 같이 푼 보고
        ActivePack                              _pack;
        uint8                                   _bClipNamesLoaded : 1; ///< 클립 이름을 한 번 모았다(팩 데이터가 바뀌면 다시 모은다)
        uint8                                   _bTypeTableReady  : 1;
        uint8                                   _bDatabaseLoaded  : 1;
        uint8                                   _bHasFit          : 1;
        uint8                                   _bExternalChange  : 1;
        uint8                                   _bPreviewValid    : 1;
        uint8                                   _bPresetsRead     : 1; ///< 목록이 슬롯의 내용이다(읽었거나 슬롯이 없다). 아니면 쓰기가 저장된 프리셋을 덮는다
        uint8                                   _bSaveAfterRead   : 1; ///< 읽기가 끝나면 저장을 잇는다(`savePreset`)
        uint32                                  _previewRevision;      ///< `_preview` 를 푼 외형 선택의 세대
    };
} // namespace sw::editor
