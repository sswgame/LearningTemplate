/**
 * @file EditorRenderedThumbnailCache.h
 * @brief 머티리얼 · 메시 · 프리팹을 미리보기 씬에서 렌더한 그림을 콘텐츠 브라우저 썸네일로 보관하는 LRU 캐시입니다(ImGui 없음).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/string.h"
#include "Core/Delegate/Subscription.h"
#include "Core/Time/TimePoint.h"

#include "Editor/Shell/GUI/Model/EditorThumbnailMap.h"
#include "Editor/Shell/GUI/Panel/Model/EditorPreviewViewport.h"

#include "Foundation/Base/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw::editor
{
    class EditorAssetIndex;

    enum class EditorThumbnailSubject : uint8;

    /**
     * @class EditorRenderedThumbnailCache
     * @brief 보이는 카드의 에셋을 하나씩 미리보기 씬에 놓고 그린 뒤, 그 렌더 타깃을 그대로 썸네일 텍스처로 듭니다(언리얼 `FThumbnailPreviewScene` · 유니티 `AssetPreview`).
     * @details `findTexture` 는 이번 프레임에 그릴 id 를 돌려주고, 없으면 렌더를 예약합니다. `update` 가 예약을 한 번에 하나씩 진행합니다 — 대상 놓기 → 에셋 읽기 → 카메라 맞춤 → 그리기 →
     *          타깃 넘겨받기(`EditorPreviewViewport::takeRenderTarget`). 그림을 CPU 로 읽어 다시 올리지 않는다.
     *          그리는 중에 카드가 화면에서 사라지면 그만두고 예약으로 되돌린다. 할 일이 없으면 씬과 그 렌더러를 놓는다.
     *          그림은 세션 동안만 남는다(유니티 `AssetPreview` 와 같다). 읽지 못했거나 그릴 메시가 없거나 셰이더 · PSO 가 실패해 대상이 빠진 에셋은 실패로 남겨 그 에셋이 바뀔 때까지 다시 해 보지 않는다.
     *          다시 그리는 때는 그 에셋이나 그것이 적은 대상의 파일이 바뀐 때(`EditorAssetIndex::computeDependencyDigest`), 셰이더를 다시 컴파일한 때(Ctrl+F8, 전부), 모듈이 다시 오른 때(프리팹)다.
     *          카드 하나가 `CaptureReadiness::kReadyWait` 동안 다 그려지지 않으면 비키고 다음 카드를 시작한다. 아직 그려 본 적이 없는 카드가 늘 먼저다.
     *          모든 호출은 UI 스레드에서 합니다.
     */
    class SW_EDITOR_API EditorRenderedThumbnailCache
    {
    public:
        /** @brief 그림 한 변(픽셀)입니다. 언리얼 썸네일의 기본 크기이고, 툴팁 미리보기(160)보다 크다. */
        static constexpr uint32 kImageSide = 256;
        /** @brief 빠진 것 없이 이어서 그려야 하는 프레임 수입니다. 렌더 스레드의 지연과 시간 누적(TAA 지터 여덟 자리)이 앞 대상의 그림을 지우는 만큼이다. */
        static constexpr uint32 kStableFrameCount = 8;

        /**
         * @brief 같은 결과로 이어서 그려진 프레임을 셉니다 — `kStableFrameCount` 를 넘으면 그 결과(`_bFailed`)로 확정합니다.
         * @details 앞 카드의 결과가 렌더 스레드의 지연만큼 늦게 들어오므로 실패 유무가 바뀌면 처음부터 센다.
         */
        struct DrawnFrameStreak
        {
            uint32 _frameCount{ 0 };
            bool   _bFailed{ false }; ///< 버린 배치가 있는 그림이다(`CaptureReadiness::countFailedBatches`)

            /** @brief 프레임 하나를 셉니다. 확정됐으면 true 입니다. 그리지 않은 프레임(@p bImageDrawn 이 거짓)은 처음부터 셉니다. */
            [[nodiscard]] bool record( bool bImageDrawn, bool bFailed )
            {
                const bool bContinued = bImageDrawn && bFailed == _bFailed;
                _frameCount           = bContinued ? _frameCount + 1 : ( bImageDrawn ? 1 : 0 );
                _bFailed              = bFailed;
                return _frameCount > kStableFrameCount;
            }
        };

        EditorRenderedThumbnailCache();
        ~EditorRenderedThumbnailCache();
        EditorRenderedThumbnailCache( const EditorRenderedThumbnailCache& )            = delete;
        EditorRenderedThumbnailCache& operator=( const EditorRenderedThumbnailCache& ) = delete;

        /**
         * @brief 예약한 렌더를 한 걸음 진행하고 넘친 그림을 놓습니다. 카드를 그리기 전에 프레임마다 한 번 부릅니다.
         * @param sourceRevision @p index 의 변경 번호입니다. 바뀌면 보이는 그림 가운데 원본이 바뀐 것만 다시 그립니다(그동안 옛 그림을 보인다). 0(아직 모름 · 임포트 중)이면 렌더를 시작하지 않습니다.
         * @param index 에셋이 무엇에 기대는지와 파일 다이제스트를 묻는 색인입니다.
         * @param now 지금 시각입니다. 카드 하나의 시한을 잽니다.
         */
        void update( uint64 sourceRevision, const EditorAssetIndex& index, MonotonicNanoseconds now );
        /** @brief @p assetID 를 렌더한 그림의 ImGui 텍스처 id 입니다(정사각). 아직 없으면 렌더를 예약하고 nullptr 입니다. 빈 경로 · `None` 은 예약하지 않습니다. */
        void* findTexture( string_view assetID, EditorThumbnailSubject subject );
        /** @brief 보이는 카드의 렌더가 남았으면 true 입니다. 그동안 패널은 연속 프레임을 청한다. */
        bool hasPendingJobs() const;
        /** @brief 그리던 것을 그만두고 미리보기 씬을 놓습니다. 그린 그림은 남깁니다(창이 접히거나 닫힐 때). */
        void releaseScene();
        /** @brief 그림과 씬을 모두 놓습니다(패널 종료). */
        void clear();

    private:
        /** @brief 썸네일 하나의 단계입니다. */
        ENUM()
        enum class EntryState : uint8
        {
            Pending, ///< 렌더를 기다리거나 그리는 중이다(옛 그림이 있으면 그것을 보인다)
            Ready,   ///< 그렸다
            Failed,  ///< 그릴 것이 없거나 읽지 못했거나 그리지 못한 배치가 있다
        };

        /** @brief 썸네일 하나입니다. */
        struct Entry
        {
            string                 _assetID; ///< 받은 그대로의 경로. 키는 소문자로 접혀 내장 도형 이름(철자를 가린다)을 찾지 못한다
            uint64                 _lastUsedFrame{ 0 };
            uint64                 _revision{ 0 };     ///< `_drawnDigest` 가 맞다고 확인한 콘텐츠 변경 번호
            uint64                 _drawnDigest{ 0 };  ///< `Ready` · `Failed` 를 정한 원본의 다이제스트(`EditorAssetIndex::computeDependencyDigest`)
            uint64                 _attemptOrder{ 0 }; ///< 마지막으로 그리기 시작한 차례(0 이면 해 본 적이 없다)
            uint32                 _targetID{ 0 };     ///< 그림이 든 미리보기 타깃(0 이면 그림이 없다)
            EditorThumbnailSubject _subject{};
            EntryState             _state{ EntryState::Pending };
        };

        /** @brief 지금 그리는 에셋입니다. */
        struct Job
        {
            string               _key; ///< `_entryMap` 의 키
            GameObjectHandle     _subject{};
            uint64               _revision{ 0 }; ///< 시작한 때의 콘텐츠 변경 번호 · 다이제스트. 그리는 동안 바뀌면 다음 `update` 가 다시 예약한다
            uint64               _drawnDigest{ 0 };
            MonotonicNanoseconds _deadline{}; ///< 이때까지 끝나지 않으면 비킨다. 셰이더를 컴파일하는 동안은 다시 센다
            DrawnFrameStreak     _drawnFrames{};
            bool                 _bFramed{ false };          ///< 에셋을 다 읽어 카메라를 맞췄다
            bool                 _bMaterialLoading{ false }; ///< 머티리얼이 아직 읽히는 중이다
        };

        /** @brief 보이는 그림 가운데 원본이 바뀐 것을 다시 예약합니다. 콘텐츠 변경 번호가 오른 항목만 다이제스트를 다시 잽니다. */
        void refreshChangedEntries( const EditorAssetIndex& index );
        /** @brief 보이는 예약 가운데 가장 오래전에 해 본 것(해 본 적이 없으면 맨 먼저, 같으면 먼저 보인 것)을 시작합니다. 대상을 놓지 못한 것은 실패로 남깁니다. */
        void startNextJob( const EditorAssetIndex& index, MonotonicNanoseconds now );
        /** @brief 그리던 것을 한 걸음 진행합니다. */
        void stepJob();
        /** @brief 시한이 지난 것을 비킵니다. 이 에셋의 읽기가 멈췄으면 오류를 남기고 실패로, 남의 일(다른 텍스처 읽기 · 그려지지 않은 뷰) 때문이면 예약으로 되돌립니다. */
        void expireJob( MonotonicNanoseconds now );
        /** @brief @p assetID 를 미리보기 씬에 놓고 그 핸들을 돌려줍니다. 놓지 못했으면 빈 핸들입니다. */
        GameObjectHandle spawnSubject( const string& assetID, EditorThumbnailSubject subject );
        /** @brief 그리던 것을 끝냅니다. 그림을 @p state 로 정하고 대상을 지웁니다. `Pending` 이면 그만둔 것이라 그림을 두고 다시 예약합니다. */
        void finishJob( EntryState state );
        /** @brief 그림의 렌더 타깃을 놓습니다. */
        static void releaseTarget( Entry& entry );
        /** @brief 종류가 @p subject 인 그림(없으면 모두)을 다시 예약합니다. 그리던 것은 옛 코드 · 셰이더로 그렸으므로 씬째 놓는다. */
        void restartEntries( optional<EditorThumbnailSubject> subject );
        /** @brief 모듈이 오르내리는 알림을 구독합니다(메인 스레드가 부른다). 이미 구독했으면 아무것도 하지 않습니다. */
        void subscribeModulePhases();
        /** @brief 모듈이 내려가기 전에 씬을 놓습니다 — 엔진이 그 모듈의 컴포넌트를 거두면 그리던 프리팹이 컴포넌트가 빠진 채 남는다. */
        void onModuleUnloading( string_view moduleName );
        /** @brief 모듈이 다시 올랐으면 프리팹을 모두 다시 예약합니다. 콘텐츠는 그대로여도 컴포넌트의 모습이 달라졌을 수 있다. */
        void onModuleTypesRegistered( string_view moduleName );

    private:
        EditorPreviewViewport     _viewport;
        EditorThumbnailMap<Entry> _entryMap;
        optional<Job>             _job;
        uint64                    _sourceRevision;
        uint32                    _shaderPassCount; ///< 마지막으로 본 셰이더 재컴파일 묶음 수(`ShaderRecompiler::getCompletedPassCount`)
        uint64                    _attemptCount;    ///< 그리기 시작한 수(`Entry::_attemptOrder`)
        Subscription              _moduleUnloadingSubscription;
        Subscription              _moduleTypesRegisteredSubscription;
    };
} // namespace sw::editor
