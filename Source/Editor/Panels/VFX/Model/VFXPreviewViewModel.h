/**
 * @file VFXPreviewViewModel.h
 * @brief VFX 미리보기 창의 모델 — 효과 파일의 방출기 표, 미리보기 씬의 효과 오브젝트 놓기 · 지금 문서 재생 걸기, 방출기 격리, 캐릭터 타깃(효과를 태워 원을 도는 애니메이션 몸). ImGui 를 모릅니다.
 * @details 패널(`VFXPreviewPanel`)은 미리보기 씬 · 뷰포트를 쥐고(`EditorPreviewPanel`) 단추 · 목록을 그리기만 한다 — 래그돌 미리보기(`RagdollPreviewViewModel`)와 같은 선이다
 *          (언리얼 Niagara 에디터의 시스템 툴킷 상태와 뷰포트가 나뉜 것과 같다). 씬은 패널이 넘긴다(모델은 씬을 갖지 않는다).
 */
#pragma once
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"
#include "Core/Path/AbsolutePath.h"
#include "Core/String/Name/hashed_string.h"

#include "Editor/Common/Workspace/Asset/EditorDocumentModel.h"
#include "Editor/Common/Workspace/Undo/EditInteraction.h"

#include "Engine/Base/EngineConstants.h"

#include "Foundation/Object/GameObjectHandle.h"

namespace sw
{
    struct PropertyInfo;
    struct TypeInfo;
    struct VFXEffectDef;

    class Scene;
    class VFXComponent;
} // namespace sw

namespace sw::editor
{
    class AssetWriter;

    class DocumentEditRecorder;
    class ReflectedXMLDocument;

    /** @brief 방출기 하나의 요약(목록 표시용)입니다. */
    struct VFXPreviewEmitterRow
    {
        string   _name{};
        string   _texturePath{};
        uint32   _maxParticles{ 0 };
        bool     _bAdditive{ false };
        LoopMode _loopMode{ LoopMode::Once };
    };

    /** @brief 미리보기 효과의 재생 수(View 가 그리는 값 — View 는 `VFXComponent` 를 보지 않는다)입니다. */
    struct VFXPreviewSubjectStats
    {
        uint64 _spawnedCount{ 0 };        ///< 이번 재생에서 만든 입자 수(GPU 방출기 포함)
        uint32 _cpuAliveCount{ 0 };       ///< CPU 방출기의 살아 있는 입자 수
        uint32 _enabledEmitterCount{ 0 }; ///< 켜진 방출기 수(격리 반영)
    };

    /** @brief 읽은 효과 파일 하나입니다(`VFXPreviewViewModel::readDocument` 가 채운다). */
    struct VFXPreviewDocument
    {
        shared_ptr<const VFXEffectDef> _pEffect{};             ///< 공유 캐시의 한 벌(표가 읽는다)
        DiskPath                       _diskPath{};            ///< 효과의 디스크 자리. 풀지 못했으면 비어 있다
        string                         _text{};                ///< 편집 사본으로 열 원문
        uint64                         _contentHash{ 0 };      ///< 읽기 앞에 잰 내용 해시(그 사이 바뀐 파일은 다음 갱신이 본다)
        uint64                         _contentSerial{ 0 };    ///< 해시를 잰 때의 감시 변경 번호
        uint8                          _bTextRead{ SW_FALSE }; ///< 원문을 읽었다(못 읽으면 편집 사본을 비운다)
    };

    /**
     * @class VFXPreviewViewModel
     * @brief VFX 미리보기 창의 상태와 명령입니다. 파일 머리말 참고.
     */
    class VFXPreviewViewModel : public EditorDocumentModel<VFXPreviewDocument>
    {
    public:
        /** @brief 격리한 방출기가 없음을 뜻하는 번호입니다(모든 방출기가 보인다). */
        static constexpr int32 kNoSolo = -1;
        /** @brief 타깃이 도는 원의 반지름(m)입니다. 효과 프레이밍(`VFXPreviewPanel` 의 1.5 m 구) 안에 든다. */
        static constexpr float32 kTargetOrbitRadius = 1.0f;
        /** @brief 타깃의 각속도(rad/s)입니다 — 걷는 속도(약 1 m/s)로 돌아 트레일이 보인다. */
        static constexpr float32 kTargetOrbitSpeed = 1.0f;
        /** @brief 효과가 타깃 몸 원점에서 올라선 높이(m)입니다 — 가슴께라 발밑 그림자에 묻히지 않는다. */
        static constexpr float32 kTargetAttachHeight = 1.0f;

        VFXPreviewViewModel();
        ~VFXPreviewViewModel();
        VFXPreviewViewModel( const VFXPreviewViewModel& )            = delete;
        VFXPreviewViewModel& operator=( const VFXPreviewViewModel& ) = delete;

        // 문서 읽기는 기반의 `loadDocument` 다(방출기 표를 다시 채우고, 다음 `syncEffect` 가 효과를 다시 걸게 한다).
        /** @brief 새 미리보기 씬 @p scene 에 효과 오브젝트 하나(`PreviewSubject`)를 스폰합니다. 효과 파일은 `syncEffect` 가 건다. */
        void populateScene( Scene& scene );
        /** @brief 다음 `syncEffect` 가 효과를 다시 걸게 합니다(Reload). */
        void requestResync() { _previewEffectPath.clear(); }
        /**
         * @brief @p pScene 의 효과가 효과 파일 @p assetPath 를 재생하게 합니다(경로가 바뀌었거나 다시 읽었거나 원문이 바뀌었을 때만). @p bUnsaved(문서 패널의 미저장 — `isDocumentDirty`)면 편집 글의 효과를 재생합니다 —
         *        값이 틀린 글은 걸지 않고 상태 줄에 알린다(앞 미리보기가 남는다). @p interaction 이 Continuous(위젯을 끄는 중)면 놓을 때까지 다시 걸지 않는다(재생이 처음으로 돌아간다).
         * @details 문서를 읽지 못했으면 부르는 쪽이 부르지 않는다. 미리보기 씬은 플레이하지 않으므로(틱만) 재생은 여기서 시작한다.
         *          프레임마다 부르므로 글을 견주지 않는다 — 미저장은 문서 스택의 판 번호 하나로 본다(언리얼 `UPackage::IsDirty` 처럼 판정이 하나다).
         */
        void syncEffect( Scene* pScene, string_view assetPath, EditInteraction interaction, bool bUnsaved );
        /** @brief @p pScene 의 효과가 있으면 그 재생 수를 @p outStats 에 담고 true 를 돌려줍니다. */
        [[nodiscard]] bool findSubjectStats( Scene* pScene, VFXPreviewSubjectStats& outStats ) const;
        /** @brief @p pScene 의 효과를 처음부터 다시 재생합니다(효과가 없으면 아무것도 하지 않는다). */
        void restartSubject( Scene* pScene ) const;
        /** @brief @p pScene 의 효과를 멈추고 입자를 비웁니다(효과가 없으면 아무것도 하지 않는다). */
        void stopSubject( Scene* pScene ) const;

        /**
         * @brief 읽은 효과 파일의 내용이 그 뒤에 바뀌었으면(카탈로그 편집기의 저장 · 바깥 편집) true 를 돌려주고 새 내용 해시를 기억합니다. 패널은 true 면 다시 읽고 다시 건다(자동 갱신).
         * @details 저장 뒤 Reload 를 누르던 왕복을 없앤다(언리얼 Niagara · 유니티 파티클 미리보기는 저장하면 그 자리에서 바뀐다). 파일 감시(`AssetHotReloadSubsystem` 의 변경 번호 —
         *          콘텐츠 루트와 작업 도메인 폴더)가 무언가 바뀌었다고 알린 프레임에만 내용 해시를 비교해, 창이 여럿이어도 평소에는 파일을 건드리지 않는다. 에디터 밖의 저장도 같은 길이다.
         *          도장(크기 · 쓰기 시각)을 비교하면 같은 틱 안에 같은 크기로 다시 쓴 저장을 놓쳤다 — 해시 캐시(`ContentHash::computeFile`)가 도장이 그대로인 동안은 파일을 열지 않는다.
         */
        [[nodiscard]] bool pollFileChanged();
        /** @brief @p diskPath 의 내용 해시가 @p inoutHash 와 다르면 true 이고 @p inoutHash 를 새 해시로 바꿉니다. 파일이 없으면 false 입니다(지운 파일은 다시 읽을 것이 없다). */
        [[nodiscard]] static bool updateContentHash( const DiskPath& diskPath, uint64& inoutHash );
        /**
         * @brief 감시 변경 번호 @p serial 이 @p inoutSeenSerial 과 다르면 @p diskPath 의 내용 해시를 @p inoutHash 와 견줘 바뀌었으면 true 입니다(`pollFileChanged` 의 몸).
         * @details 파일을 읽지 못하면(쓰는 중) 번호를 소비하지 않는다. 소비하면 같은 저장을 다시 보지 않아 다음 변경까지 갱신이 멈춘다.
         */
        [[nodiscard]] static bool pollContentChange( const DiskPath& diskPath, uint64 serial, uint64& inoutSeenSerial, uint64& inoutHash );
        /**
         * @brief 바뀐 효과 파일 @p assetPath 를 공유 캐시에서 먼저 새 글로 다시 읽습니다(`AssetHotReloadSubsystem::applySavedAsset` — 감시 사건이 뒤늦게 와도 같은 저장을 두 번 읽지 않게 도장을 남긴다).
         * @details 그래야 다시 연 문서와 다시 건 효과가 새 정의다. View 가 작업 공간 헤더를 보지 않게 여기를 지난다.
         */
        static void applySavedAsset( string_view assetPath );

        // ------------------------------------------------------------------------------
        // 편집 — 고른 방출기의 프로퍼티를 그리드가 고치면 그 칸만 원문에 쓴다(`ReflectedXMLDocument`). 저장하기 전에도 미리보기가 편집한 효과를 재생한다(`syncEffect`).
        // ------------------------------------------------------------------------------
        /** @brief 편집 알림 창구를 겁니다(패널이 만들 때 한 번). */
        void registerDocumentEditRecorder( const DocumentEditRecorder& recorder );
        /** @brief 문서 원문입니다(되돌리기 단계). 열지 않았으면 빈 글입니다. */
        string captureText() const;
        /** @brief 되돌리기 단계의 원문을 적용합니다. 읽지 못하면 문서를 그대로 두고 false 입니다(`ReflectedXMLDocument::applyText`). */
        [[nodiscard]] bool applyText( string_view text );
        /** @brief 원문을 읽은 자리에 씁니다. 편집 사본이 없거나(`isEditable` 이 false) 쓰지 못하면 상태 줄에 까닭을 두고 false 입니다. */
        [[nodiscard]] bool saveDocument( AssetWriter& writer );
        /** @brief 이 효과를 고칠 수 있으면 true 입니다. 물려받은 효과(`_base`)는 부모와 다른 칸만 쓴다. */
        [[nodiscard]] bool isEditable() const;
        /** @brief 물려받은 부모의 에셋 id 입니다. 부모가 없으면 빈 글입니다. */
        const string& getBaseID() const;
        /** @brief 고른 방출기의 그리드가 감출 칸입니다 — 부모에 있는 방출기의 이름(열쇠)은 바꾸면 다른 방출기가 된다. */
        vector<hashed_string> collectHiddenProperties() const;
        /** @brief 고른 방출기 번호입니다. 고르지 않았거나 사라졌으면 비어 있습니다. */
        optional<uint32> getSelectedEmitter() const;
        /** @brief 방출기 @p emitterIndex 를 고릅니다(보기 상태 — 되돌리기에 남지 않는다). */
        void selectEmitter( uint32 emitterIndex ) { _selectedEmitter = emitterIndex; }
        /** @brief 고른 방출기의 인스턴스와 형식입니다(그리드 대상). 없으면 nullptr 입니다. */
        void*                  editSelectedEmitter();
        static const TypeInfo* getEmitterType();
        /** @brief 그리드가 고른 방출기의 @p property 를 고쳤습니다 — 원문에 쓰고 알린다. */
        void commitEmitterProperty( const PropertyInfo& property );
        /** @brief 고른 방출기를 복사해 뒤에 놓고 그것을 고릅니다. */
        void duplicateSelectedEmitter();
        /** @brief 고른 방출기를 뺍니다. 마지막 하나는 빼지 않는다(방출기 없는 효과는 로드 오류다). */
        void removeSelectedEmitter();

        const vector<VFXPreviewEmitterRow>& getEmitterRows() const { return _listEmitterRow; }

        // 방출기 격리(언리얼 Niagara 에디터의 Isolate). 멈춤 · 한 프레임 걸음 · 속도는 미리보기 공통 재생 막대(`EditorPreviewPanel` — 씬 시간 배율)가 맡는다.
        /** @brief 방출기 @p emitterIndex 만 보이게 합니다. 이미 그 방출기만 보이면 격리를 풉니다(토글). 음수면 격리를 풉니다. 저장되는 효과는 바뀌지 않는다(보기 상태). */
        void toggleSolo( int32 emitterIndex );
        /** @brief 격리한 방출기 번호입니다(`kNoSolo` 면 모두 보인다). */
        int32 getSoloEmitter() const { return _soloEmitter; }
        /** @brief 격리 상태 @p soloEmitter 에서 방출기 @p emitterIndex 가 켜지는지입니다(격리가 없으면 모두 켜진다). */
        [[nodiscard]] static bool computeEmitterEnabled( int32 soloEmitter, uint32 emitterIndex );
        /**
         * @brief @p pScene 의 효과에 격리를 걸고, 캐릭터 타깃을 놓고 움직입니다. 패널이 프레임마다 효과를 건 뒤 한 번 부른다(동기화 지점).
         * @param frameDeltaSeconds 이번 에디터 프레임의 시간입니다. 씬의 시간 배율(재생 막대의 멈춤 · 한 프레임 · 속도 — `ScenePreviewPolicy::_timeScale`)을 곱해 타깃이 효과와 같은 시간으로 돈다.
         */
        void syncPlayback( Scene* pScene, float32 frameDeltaSeconds );

        // 캐릭터 타깃(애니메이션이 도는 몸에 효과를 붙여 트레일 · 잔상 · 손 효과를 본다 — 언리얼 Niagara 미리보기의 Preview Mesh)
        /** @brief 입력란이 직접 고치는 타깃 프리팹 경로입니다(Spawn 을 눌러야 적용한다). */
        string& editTargetPrefabPath() { return _targetPrefabPath; }
        /** @brief 입력란의 타깃 경로를 확정하고 다음 `syncPlayback` 이 몸을 놓게 합니다. 빈 경로면 타깃을 치웁니다(효과는 원점에 선다). */
        void commitTargetPrefabPath();
        /** @brief 놓은 타깃 몸이 있으면 true 입니다(감시 값 `Editor.VFXPreviewHasTarget`). */
        [[nodiscard]] bool hasTarget( Scene* pScene ) const;
        /** @brief 타깃이 원을 따라 도는 자리입니다(반지름 `kTargetOrbitRadius`, 높이 0). 각은 라디안입니다. */
        [[nodiscard]] static float3 computeOrbitPosition( float32 angle );

    private:
        /** @brief 미리 보기의 표는 씬의 효과와 같은 한 벌을 읽는다(공유 캐시 — 핫 리로드가 떼어 낸 새 객체도 다시 열면 받는다). */
        ToolAssetLoadResult readDocument( string_view path, VFXPreviewDocument& outStaged, string& outStatus ) const override;
        void                applyDocument( string_view path, VFXPreviewDocument&& staged, ToolAssetLoadResult result ) noexcept override;
        /** @brief @p pScene 의 효과입니다. 씬이 없으면 nullptr 입니다(이 호출 안에서만 씁니다). */
        [[nodiscard]] VFXComponent* findSubject( Scene* pScene ) const;
        /** @brief 편집 중인 인스턴스에서 방출기 표를 다시 채웁니다(고칠 수 없는 효과는 공유 캐시의 표 그대로다). */
        void refreshEmitterRows();
        /** @brief 확정한 타깃 몸을 놓거나(경로가 바뀌었을 때만) 치우고, 효과 오브젝트를 몸에 붙이거나 원점으로 되돌립니다. */
        void syncTarget( Scene& scene, VFXComponent& subject );

    private:
        unique_ptr<ReflectedXMLDocument> _pDocument;       ///< 편집 사본(원문이 정본)
        optional<uint32>                 _selectedEmitter; ///< 고른 방출기(`getSelectedEmitter` 가 범위를 본다)
        vector<VFXPreviewEmitterRow>     _listEmitterRow;
        string                           _previewEffectPath;   ///< 미리보기 효과에 건 효과 경로(비면 다음 `syncEffect` 가 다시 건다)
        DiskPath                         _loadedDiskPath;      ///< 읽은 효과의 디스크 경로(자동 갱신이 내용 해시를 본다). 풀지 못했으면 비어 있다
        string                           _targetPrefabPath;    ///< 입력란의 타깃 프리팹 경로(Spawn 을 눌러야 적용한다)
        string                           _activeTargetPath;    ///< Spawn 으로 확정한 타깃 경로(비면 타깃 없음)
        uint64                           _loadedContentHash;   ///< 읽을 때의 내용 해시(0 = 아직 없음)
        uint64                           _seenContentSerial;   ///< 마지막으로 해시를 비교한 때의 감시 변경 번호(`AssetHotReloadSubsystem::getContentChangeSerial`)
        GameObjectHandle                 _subject;             ///< `populateScene` 이 놓은 효과 오브젝트(이름으로 다시 찾지 않는다)
        GameObjectHandle                 _target;              ///< 놓은 타깃 몸
        float32                          _orbitAngle;          ///< 타깃이 원을 도는 각(라디안)
        int32                            _soloEmitter;         ///< 격리한 방출기(`kNoSolo` 면 없음)
        uint8                            _bTargetAttached : 1; ///< 효과 오브젝트가 지금 타깃에 붙어 있다
        uint8                            _bTargetPending  : 1; ///< 다음 `syncPlayback` 이 확정 경로로 타깃을 다시 놓는다(Spawn · 새 씬). 실패해도 내린다 — 매 프레임 다시 놓지 않는다
        uint8                            _bPreviewStale   : 1; ///< 원문이 바뀌어 다음 `syncEffect` 가 효과를 다시 건다(놓은 뒤 — 끄는 동안은 미룬다)
        [[maybe_unused]] uint8           _reserved        : 5;
    };
} // namespace sw::editor
