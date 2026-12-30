/**
 * @file SequencerViewModel.h
 * @brief 시퀀서 창의 ViewModel — 시퀀스 문서(읽기 · 쓰기 · 되돌리기 글), 미리보기 재생기와 지금 프레임, 바인딩 문맥(이 시퀀스를 트는 지금 씬의 `SequencePlayerComponent`),
 *        에디터 선택, 바인딩이 가리키는 오브젝트, 뷰포트 미리보기 적용 · 풀기, 선택 묶기를 맡습니다. ImGui 를 모릅니다(`docs/agents/EditorUI.md` MVVM 계약).
 * @details 문서 편집 명령과 그 되돌리기 이름은 `SequenceEditModel` 이 가진다(`editDocument`). 묶기는 씬 데이터(플레이어의 바인딩 표)라 그 오브젝트의 수정으로 되돌리기 한 단계를 남기고(`EditorTransaction`), 미리보기는 씬에 프레임을 적용할 뿐 기록하지 않는다
 *          (언리얼 Sequencer 가 레벨의 Level Sequence Actor 로 여는 것과 같다).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_map.h"
#include "Core/Container/vector.h"
#include "Core/Memory/Memory.h"

#include "Editor/Base/Workspace/Asset/EditorAssetTypeRegistry.h"
#include "Editor/Panels/Asset/Animation/Model/SequenceEditModel.h"

#include "Engine/Gameplay/Sequencer/SequenceAsset.h"
#include "Engine/Gameplay/Sequencer/SequencePlayback.h"
#include "Engine/Gameplay/Sequencer/SequenceTimelineUtil.h"
#include "Engine/World/Object/GameObject/GameObjectHandle.h"

namespace sw
{
    class SequencePlayer;
    class SequencePlayerComponent;
} // namespace sw

// 시퀀서 타임라인의 클립 배치(시작 · 끝 · 종류 · 개수)를 떠 두고 바뀌었는지 봅니다. ImGui 를 모릅니다(EditorTest 가 테스트합니다).
namespace sw::editor
{
    /** @brief 클립 하나의 배치입니다. */
    struct SequenceClipTiming
    {
        int32            _start{ 0 };
        int32            _end{ 0 };
        SequenceItemType _type{ SequenceItemType::Clip };

        // 항목 띠(더하기 · 지우기 · 사본 · 구간 끌기)를 그리기 전후의 배치를 비교합니다.
        /** @brief 항목들의 배치를 @p outListTiming 에 뜹니다(앞 내용은 버린다 — 멤버 버퍼를 다시 쓰면 프레임마다 할당하지 않는다). */
        static void captureTiming( const vector<SequenceTrackItem>& listItem, vector<SequenceClipTiming>& outListTiming );
        /** @brief 떠 둔 배치와 지금 항목들의 개수 · 시작 · 끝 · 종류 가운데 하나라도 다르면 true 입니다. */
        static bool hasTimingChanged( const vector<SequenceClipTiming>& listTimingBefore, const vector<SequenceTrackItem>& listItem );
    };

    class AssetWriter;
    class DocumentEditRecorder;

    /** @brief 시퀀서 창이 한 프레임 그릴 씬 쪽 값입니다. 포인터 · 참조를 두지 않는다(MVVM 계약). */
    struct SequencerSceneViewState
    {
        unordered_map<uint32, string> _boundName{};               ///< 문맥 플레이어의 칸에 묶인 살아 있는 오브젝트 이름(바인딩 id 로 찾는다, 없으면 묶이지 않았다)
        string                        _contextName{};             ///< 바인딩 문맥 플레이어의 오브젝트 이름
        string                        _selectionName{};           ///< 에디터에서 고른 오브젝트 이름
        uint8                         _bHasContext{ SW_FALSE };   ///< 이 시퀀스를 트는 플레이어가 지금 씬에 있다
        uint8                         _bHasSelection{ SW_FALSE }; ///< 메인 씬에서 고른 오브젝트가 있다
    };

    /**
     * @class SequencerViewModel
     * @brief 시퀀서 창의 문서 · 미리보기 · 씬 쪽 상태와 명령입니다. 파일 머리말 참고.
     */
    class SequencerViewModel
    {
    public:
        SequencerViewModel();
        ~SequencerViewModel();

        // 문서(`EditorModelDocumentPanel` 의 모델 계약)
        /** @brief 문서의 편집 알림 창구를 겁니다(`EditorDocumentModel::setDocumentEditRecorder`). */
        void setDocumentEditRecorder( const DocumentEditRecorder& recorder );
        /**
         * @brief @p path 의 시퀀스를 읽습니다. 앞 문서의 재생을 끝내고 미리보기를 풀고, 지금 프레임을 타임라인 처음으로, 바인딩 문맥을 그 시퀀스를 트는 첫 플레이어로 맞춥니다.
         * @return `Invalid` 면 문서 · 고름 · 미리보기가 그대로입니다.
         */
        [[nodiscard]] ReadResult loadDocument( string_view path );
        /** @brief 지금 문서(메모 포함)의 XML 글입니다. */
        string captureText() const;
        /** @brief 되돌리기가 준 글로 문서를 바꿉니다. 읽지 못하면 문서를 그대로 두고 false 입니다. */
        [[nodiscard]] bool applyText( string_view text );
        /** @brief 문서를 읽은 자리에 씁니다. 연 문서가 없거나 쓰지 못하면 false 입니다(실패는 로그). */
        [[nodiscard]] bool saveDocument( AssetWriter& writer ) const;
        /** @brief 편집 명령을 부를 문서입니다. */
        SequenceEditModel&       editDocument() { return _document; }
        const SequenceEditModel& getDocument() const { return _document; }

        // 미리보기 재생
        /** @brief 시간 막대의 지금 프레임입니다. */
        int32 getCurrentFrame() const { return _currentFrame; }
        /** @brief 지금 프레임을 @p frame 으로 옮기고 씬에 적용합니다. 재생 중이면(일시정지 포함) 재생기도 그 프레임으로 갑니다. */
        void seekFrame( int32 frame );
        /** @brief 지금 프레임부터 @p direction 으로 반복 재생합니다(재생 · 거꾸로 재생 단추). */
        void playPreview( PlayDirection direction );
        /** @brief 재생을 멈춰 둡니다. */
        void pausePreview();
        /** @brief 재생을 끝내고 타임라인 처음을 적용한 뒤, 들어간 구간을 나가고 컷을 풉니다. */
        void stopPreview();
        /** @brief 재생 중이면 @p deltaSeconds 만큼 나아가 그 프레임을 씬에 적용합니다. */
        void updatePreview( float32 deltaSeconds );
        /** @brief 지금 프레임을 씬에 적용합니다(키 · 클립 · 컷 · 구간 동작 — 뷰포트 미리보기, 되돌리기 없음). */
        void previewCurrentFrame();
        /** @brief 재생 중이고 일시정지가 아니면 true 입니다. */
        [[nodiscard]] bool isPreviewPlaying() const;
        /** @brief 거꾸로 재생하면 true 입니다. */
        [[nodiscard]] bool isPreviewReversed() const;

        // 씬
        /** @brief 문서의 바인딩 문맥 · 선택 · 바인딩 대상 이름을 모읍니다(@p outState 를 비우고 채운다). */
        void gather( SequencerSceneViewState& outState ) const;
        /**
         * @brief 바인딩 @p bindingID 를 에디터에서 고른 오브젝트에 묶습니다. 문맥 플레이어 오브젝트의 수정으로 되돌리기 한 단계("Bind Sequence Object")를 남긴다.
         * @return 문맥이나 고른 오브젝트가 없어 묶지 못했으면 false 입니다.
         */
        bool bindSelection( uint32 bindingID ) const;
        /** @brief 바인딩 문맥에서 묶이지 않은(스폰 항목도 아닌) 바인딩 수입니다. 문맥이 없으면 스폰하지 않는 모든 바인딩입니다. */
        [[nodiscard]] uint32 countUnboundBindings() const;
        /** @brief @p track 의 대상(바인딩 문맥으로 찾는다)의 지금 채널 값을 @p pOutArrValue 에 읽습니다. 대상이 없거나 읽지 못하면 false 입니다. */
        [[nodiscard]] bool readTrackValues( const SequenceKeyTrack& track, float32* pOutArrValue, uint32 valueCapacity ) const;
        /** @brief 프로퍼티 트랙이 가리키는 대상 값의 성분 수입니다. 대상이나 값이 없으면 0 입니다. */
        [[nodiscard]] uint32 findPropertyChannelCount( const SequenceKeyTrack& track ) const;

        /** @brief 창이 다루는 문서 종류(시퀀스)입니다. */
        [[nodiscard]] static EditorAssetType getDocumentType();

    private:
        /** @brief 이 시퀀스를 트는 지금 씬의 플레이어입니다(고른 것이 사라졌으면 첫 것). 없으면 nullptr 입니다. */
        SequencePlayerComponent* findBindingContext() const;
        /** @brief 문서를 새로 읽었다 — 그 시퀀스를 트는 첫 플레이어를 바인딩 문맥으로 고릅니다(없으면 비운다). */
        void resetContext();
        /** @brief 지금 씬과 바인딩 문맥(이 시퀀스를 트는 플레이어)의 표 · fps 로 만든 재생 문맥입니다. 플레이어가 없으면 빈 표와 기본 fps 다. @p asset 은 호출 동안 살아 있어야 한다. */
        SequencePlayback::Context makePlaybackContext( const SequenceAsset& asset ) const;
        /** @brief @p asset 의 지금 프레임을 바인딩 문맥으로 씬에 적용합니다. */
        void applyCurrentFrame( const SequenceAsset& asset );
        /** @brief 저장 · 되돌리기 글이 쓰는 애셋입니다(문서의 메모 칸을 애셋에 담는다). */
        SequenceAsset captureAsset() const;

    private:
        SequenceEditModel           _document;      ///< 애셋 · 고른 번호 · 편집 명령
        string                      _documentPath;  ///< 읽은 문서의 에셋 id(바인딩 문맥 · 저장 자리). 아직 읽지 않았으면 비었다
        unique_ptr<SequencePlayer>  _previewPlayer; ///< 미리보기 재생기(늘 있다)
        SequencePlayback            _preview;       ///< 미리보기가 씬에 건 구간 동작(소리 · 애니메이션) · 카메라 컷. 스폰은 하지 않는다
        vector<SequenceBindingSlot> _listNoSlot;    ///< 플레이어가 없을 때 재생 문맥이 가리키는 빈 표(읽기만 한다)
        GameObjectHandle            _contextPlayer; ///< 바인딩 문맥으로 고른 플레이어의 오브젝트
        int32                       _currentFrame;  ///< 시간 막대의 지금 프레임
    };
} // namespace sw::editor
