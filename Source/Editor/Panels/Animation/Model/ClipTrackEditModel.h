/**
 * @file ClipTrackEditModel.h
 * @brief 클립 미리보기 창의 알림 · 커브 트랙 편집 모델입니다 — 열린 클립이 나온 원본 모델의 곁 데이터(`<모델>.clips.json`)에서 그 클립의 반복 · 알림 · 커브를
 *        고치고, 저장하면 원본을 다시 임포트하게 합니다. ImGui 와 씬을 모릅니다.
 * @details `.animclip` 은 임포트 산출물이라 알림 · 커브의 저작 데이터는 원본 곁 파일이다(유니티가 애니메이션 이벤트를 모델 임포터 설정에 두는 자리이고,
 *          화면은 언리얼 Animation Sequence 에디터의 Notifies · Curves 트랙이다). 클립 파일은 내용 키의 공유 저장소에 있어 저장 → 다시 임포트 뒤에는 경로가 바뀐다.
 *          그래서 문서의 정체는 (원본 모델, 클립 이름)이고, 다시 임포트한 클립은 원본의 애니메이션 셋에서 같은 이름으로 다시 찾는다(`takeImportedClipPath`).
 *          읽기는 임포터의 `ModelImportAnimation::readClipData` 하나다(에디터 쪽 사본 파서를 두지 않는다). 쓰기는 `makeClipDataText` 이고,
 *          같은 파일의 다른 클립 줄은 저장할 때 디스크에서 다시 읽어 그대로 싣는다(연 뒤 바깥에서 고친 다른 클립을 덮지 않는다).
 *          편집 하나가 값 하나의 범위(유한 · 클립 길이 안 · 곡선 시각 순증가)를 먼저 본다. 어긋난 편집은 내용도 되돌리기 기록도 바꾸지 않고 이유를 돌려준다.
 */
#pragma once
#include "Core/Base/Duration.h"
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/expected.h"
#include "Core/Container/string.h"
#include "Core/Container/vector.h"
#include "Core/Path/AbsolutePath.h"

#include "Editor/Common/Workspace/Undo/EditorDocumentState.h"

#include "Engine/Animation/AnimationClip.h"

namespace sw::editor
{
    class AssetWriter;

    /**
     * @brief 클립 하나의 곁 데이터(반복 · 알림 · 커브)입니다. 되돌리기 한 단계의 값이기도 합니다.
     * @details 임포터가 읽는 `ModelImportAnimation::ClipExtra` 와 같은 세 칸이다. 그 헤더는 임포터 내부 전용(cgltf 를 끈다)이라 모델 헤더가 include 하지 않고, 두 값은 `.cpp` 에서 옮긴다.
     */
    struct ClipTrackContent
    {
        vector<AnimationNotifyEvent> _listNotify; ///< 파일에 적힌 순서(시각순이 아니다 — 임포트가 시각순으로 넣는다)
        vector<AnimationClipCurve>   _listCurve;  ///< 곡선마다 키는 시각 오름차순
        optional<LoopMode>           _loopMode;   ///< 적지 않았으면 값이 없다(원본 클립의 기본). `Once` 또는 `Loop` 다
    };

    /** @brief 곁 데이터 파일의 클립 줄 하나(원본 안의 클립 이름과 그 내용)입니다. */
    struct ClipTrackEntry
    {
        string           _name;
        ClipTrackContent _content;
    };

    /**
     * @class ClipTrackEditModel
     * @brief 클립 하나의 곁 데이터와 그 편집 기록 · 고른 알림 · 고른 곡선 키입니다. 파일 머리말 참고.
     */
    class ClipTrackEditModel
    {
    public:
        using InteractionDelegate = EditorDocumentState<ClipTrackContent>::InteractionDelegate;

        /** @brief 고른 것이 없음을 뜻하는 번호입니다(`getSelectedNotify` · `getSelectedCurve` · `getSelectedKey`). */
        static constexpr int32 kNoSelection = -1;

        /**
         * @brief 되돌리기를 @p stack(클립 미리보기 창의 문서 스택)에 올립니다. 스택은 이 모델보다 오래 산다.
         * @param readInteraction 위젯을 끄는 중인지 읽습니다. 끄는 동안의 편집은 한 단계다(`flushEdit` 가 놓은 뒤 올린다). 묶지 않으면 편집마다 한 단계다.
         */
        explicit ClipTrackEditModel( CommandStack& stack, InteractionDelegate readInteraction = {} );

        // --- 열기 · 저장 ---------------------------------------------------------------------------------------------

        /**
         * @brief 클립 @p clipPath(에셋 id)의 곁 데이터를 엽니다. 클립을 읽지 못했거나 원본 모델을 찾지 못하면 고칠 수 없는 채로 열리고 까닭은 상태 줄에 둔다.
         * @details 원본은 이 클립을 적은 애니메이션 셋(에디터 참조 색인)에서 임포트 원본 규칙(`AssetIdentityRules::findImportedSource`)으로 찾는다. 색인이 아직 훑는 중이면
         *          `update` 가 준비된 뒤 다시 찾는다. 같은 내용의 클립을 여러 모델이 나눠 쓰면 이름순 첫 모델을 고친다(다른 모델의 클립은 그 모델을 다시 임포트할 때 갈린다).
         *          곁 데이터는 문서를 연 뒤 늦게 열릴 수 있어 읽기마다 저장할 쓰기 문(@p writer — 창의 것)을 받아 그 자리에서 디스크 기준을 뜬다(기준 없이 여는 길이 없다).
         */
        void openClip( AssetWriter& writer, string_view clipPath );
        /**
         * @brief 원본 모델 @p sourcePath(디스크)의 곁 데이터에서 클립 @p clipName 을 엽니다(`openClip` 의 몸통, 테스트가 직접 부른다). 기록을 지우고 "저장된 상태" 로 맞춥니다.
         * @return 곁 데이터를 읽지 못하면 이유이고 열린 내용은 부르기 전 그대로입니다.
         */
        [[nodiscard]] expected<void> openSource( AssetWriter& writer, const AbsolutePath& sourcePath, string_view clipName, Duration clipLength );
        /** @brief 원본을 아직 찾지 못했으면 참조 색인이 바뀐 뒤 다시 찾습니다. 창이 그리기마다 부른다. */
        void update( AssetWriter& writer );
        /**
         * @brief 곁 데이터 파일을 다시 쓰고 원본을 다시 임포트하게 합니다. 고칠 수 없거나 쓰지 못하면 쓰지 않고 이유를 돌려줍니다. 성공하면 "저장된 상태" 로 맞춥니다.
         * @details 이 클립의 줄만 바꾼다. 내용이 빈 클립(반복 · 알림 · 커브 모두 없음)은 줄을 적지 않는다. 클립 줄은 이름순이라 같은 내용은 같은 바이트다.
         *          연 뒤 바깥에서 바뀌거나 새로 생긴 파일이면 한 번 거절하고, 다시 저장하면 쓴다.
         */
        [[nodiscard]] expected<void> save( AssetWriter& writer );
        /** @brief 저장이 쓸 곁 데이터 파일의 디스크 자리입니다. 고칠 수 없으면 빈 경로입니다. */
        [[nodiscard]] AbsolutePath getClipDataPath() const;
        /**
         * @brief 저장 뒤 다시 임포트가 끝나 이 클립 이름이 다른 파일을 가리키면 그 경로를 한 번 돌려줍니다(창이 그 문서를 연다). 아직이거나 그대로면 없음입니다.
         * @details 임포트가 도는 동안은 셋을 읽지 않는다(옆 폴더를 다시 쓰는 중이다). 저장 뒤 더 고친 편집이 있는 동안도 없음이다.
         */
        [[nodiscard]] optional<string> takeImportedClipPath();
        /** @brief 클립 줄 @p listEntry 를 적힌 순서대로 곁 데이터 파일 글로 만듭니다. 임포터의 `readClipData` 가 그대로 읽는 형식입니다. 이름에 잘못된 UTF-8 이 있거나 두 클립의 이름이 대소문자를 빼고 같으면 오류입니다. */
        [[nodiscard]] static expected<string> makeClipDataText( const vector<ClipTrackEntry>& listEntry );

        // --- 조회 ----------------------------------------------------------------------------------------------------

        const ClipTrackContent& getContent() const { return _content; }
        /** @brief 원본을 찾아 곁 데이터를 열었으면 true 입니다. */
        bool isEditable() const { return _sourcePath.empty() == false; }
        /** @brief 저장 지점 뒤에 편집이 있으면 true 입니다(편집 단계 번호). 창의 미저장 판정이 이것을 따른다 — 창 스택에는 저장이 쓰지 않는 미리보기 씬 편집도 오른다. */
        bool     isUnsaved() const { return _state.isUnsaved(); }
        Duration getClipLength() const { return _clipLength; }
        /** @brief 연 클립 파일(임포트 결과)에 구워진 알림 수입니다 — 저장 뒤 다시 임포트한 클립이 편집을 담았는지 본다. 클립을 읽지 못했으면 0 입니다. */
        uint32        getImportedNotifyCount() const { return _importedNotifyCount; }
        const string& getStatus() const { return _status; }

        // --- 편집 ----------------------------------------------------------------------------------------------------
        // 실패하면 내용을 바꾸지 않고 되돌리기 기록도 남기지 않은 채 이유(`Error`)를 돌려줍니다. 위젯 끌기 한 번은 되돌리기 한 단계입니다.

        /** @brief 반복 덮어쓰기를 정합니다. 값이 없으면 원본 클립의 기본을 따른다. 쿠킹된 클립은 반복 여부 한 비트만 담아 `PingPong` 은 받지 않는다. */
        [[nodiscard]] expected<void> setLoopMode( optional<LoopMode> loopMode );
        /** @brief 알림을 끝에 더하고 그것을 고릅니다. 이름은 비지 않아야 하고 시각은 0 이상 · 클립 길이 이하입니다. */
        [[nodiscard]] expected<void> addNotify( const hashed_string& name, float32 time );
        [[nodiscard]] expected<void> removeNotify( uint32 notifyIndex );
        [[nodiscard]] expected<void> setNotifyName( uint32 notifyIndex, const hashed_string& name );
        /**
         * @brief 알림의 시각과 구간 길이를 정합니다(길이 0 이면 한 번 울리는 알림). 시작이 0 보다 앞이거나 끝이 클립 길이를 넘으면 실패합니다.
         * @details 시각만 · 길이만 고치는 칸도 이것 하나를 부른다. 구간의 시작 가장자리를 끌면 둘이 함께 바뀌어 되돌리기 한 단계여야 한다.
         */
        [[nodiscard]] expected<void> setNotifySpan( uint32 notifyIndex, float32 time, Duration duration );
        /** @brief 빈 곡선을 끝에 더하고 그것을 고릅니다. 이름은 비지 않고 이 클립의 곁 데이터 안에서 겹치지 않아야 합니다. */
        [[nodiscard]] expected<void> addCurve( const hashed_string& name );
        [[nodiscard]] expected<void> removeCurve( uint32 curveIndex );
        /** @brief 곡선에 키를 시각 자리에 넣고 그것을 고릅니다. 같은 시각의 키가 있으면 실패합니다(임포터는 순증가만 받는다). */
        [[nodiscard]] expected<void> addCurveKey( uint32 curveIndex, float32 time, float32 value );
        [[nodiscard]] expected<void> removeCurveKey( uint32 curveIndex, uint32 keyIndex );
        /** @brief 키의 시각 · 값을 바꿉니다. 시각은 이웃 키 사이에 머물러야 합니다(순서를 바꾸지 않는다). */
        [[nodiscard]] expected<void> setCurveKey( uint32 curveIndex, uint32 keyIndex, float32 time, float32 value );
        /** @brief 쥔 끄는 구간이 있고 위젯을 놓았으면 한 단계로 올립니다. 창이 그리기마다 부른다. */
        void flushEdit() { _state.flush(); }

        // --- 고름(편집 기록에 들지 않는다) -----------------------------------------------------------------------------
        // 문서를 열거나 고른 것을 지우면 풀린다. 번호라 되돌리기로 범위를 벗어나면 없음으로 답한다.

        void                selectNotify( int32 notifyIndex );
        void                selectCurveKey( int32 curveIndex, int32 keyIndex );
        [[nodiscard]] int32 getSelectedNotify() const;
        [[nodiscard]] int32 getSelectedCurve() const;
        [[nodiscard]] int32 getSelectedKey() const;

    private:
        using CaptureDelegate = EditorDocumentState<ClipTrackContent>::CaptureDelegate;
        using ApplyDelegate   = EditorDocumentState<ClipTrackContent>::ApplyDelegate;
        using MeasureDelegate = EditorDocumentState<ClipTrackContent>::MeasureDelegate;

        /** @brief 열린 문서를 비웁니다(고칠 수 없는 상태). 기록도 지운다. */
        void close();
        /** @brief 클립 `_clipPath` 를 적은 애니메이션 셋에서 원본 모델을 찾아 엽니다. 색인이 준비되지 않았으면 false 이고 `update` 가 다시 부른다. */
        [[nodiscard]] bool openFromReferenceIndex( AssetWriter& writer );
        /** @brief 편집 창구(`DocumentEditRecorder::edit`)로 @p mutate 를 부릅니다(부르는 쪽이 검사를 마쳤다 — 늘 바뀐 것으로 본다). 이 .cpp 만 쓴다. */
        template <typename TMutate>
        void                         commitEdit( string_view label, TMutate&& mutate );
        [[nodiscard]] expected<void> validateEditable() const;
        [[nodiscard]] expected<void> validateNotifyIndex( uint32 notifyIndex ) const;
        /** @brief 알림 구간 [@p time, @p time + @p duration] 이 유한하고 클립 안이 아니면 오류입니다. */
        [[nodiscard]] expected<void> validateNotifySpan( float32 time, Duration duration ) const;
        [[nodiscard]] expected<void> validateCurveKeyIndex( uint32 curveIndex, uint32 keyIndex ) const;

    private:
        ClipTrackContent                      _content;
        EditorDocumentState<ClipTrackContent> _state;          ///< 저장한 글(이 클립 줄) · 되돌리기
        AbsolutePath                          _sourcePath;     ///< 원본 모델의 디스크 자리. 비면 고칠 수 없다
        string                                _sourceID;       ///< 원본 모델의 에셋 id(표시 · 다시 임포트 요청)
        string                                _animationSetID; ///< 이 클립을 적은 원본의 애니메이션 셋(다시 임포트한 클립을 같은 이름으로 찾는다)
        string                                _clipPath;       ///< 연 클립의 에셋 id(`openClip`)
        string                                _clipName;       ///< 원본 안의 클립 이름(곁 데이터의 키)
        string                                _status;
        Duration                              _clipLength;
        optional<uint64>                      _resolveSerial;       ///< 원본 찾기가 진 때의 콘텐츠 변경 번호(같으면 다시 찾지 않는다). 찾아 본 적이 없으면 값이 없다
        optional<uint64>                      _importSerial;        ///< 다시 임포트한 클립을 마지막으로 찾아 본 때의 콘텐츠 변경 번호(같으면 셋을 다시 읽지 않는다)
        uint32                                _importedNotifyCount; ///< `getImportedNotifyCount`
        int32                                 _selectedNotify;      ///< 고른 알림(`_listNotify` 번호, 없으면 -1)
        int32                                 _selectedCurve;       ///< 고른 곡선(`_listCurve` 번호, 없으면 -1)
        int32                                 _selectedKey;         ///< 고른 곡선의 고른 키(없으면 -1)
        uint8                                 _bResolvePending : 1; ///< 원본을 아직 찾지 못했다(색인이 바뀌면 다시 찾는다)
        uint8                                 _bAwaitingImport : 1; ///< 저장한 뒤 다시 임포트가 끝나기를 기다린다
        uint8                                 _bNoDataFile     : 1; ///< 열 때 곁 데이터 파일이 없었다(그 뒤 생겼으면 저장이 한 번 거절한다)
    };
} // namespace sw::editor
