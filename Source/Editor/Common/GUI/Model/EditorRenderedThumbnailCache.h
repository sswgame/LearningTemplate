/**
 * @file EditorRenderedThumbnailCache.h
 * @brief 머티리얼 · 메시 · 프리팹을 미리보기 씬에서 렌더한 그림을 콘텐츠 브라우저 썸네일로 보관하는 LRU 캐시입니다(ImGui 없음).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/LRUCache.h"
#include "Core/Container/string.h"

#include "Editor/Common/GUI/Panel/Model/EditorPreviewViewport.h"

#include "Foundation/Object/GameObjectHandle.h"

namespace sw
{
    struct AABB;

    class GameObjectManager;
} // namespace sw

namespace sw::editor
{
    enum class EditorThumbnailSubject : uint8;

    /**
     * @class EditorRenderedThumbnailCache
     * @brief 보이는 카드의 에셋을 하나씩 미리보기 씬에 놓고 그린 뒤, 그 렌더 타깃을 그대로 썸네일 텍스처로 듭니다(언리얼 `FThumbnailPreviewScene` · 유니티 `AssetPreview`).
     * @details `findTexture` 는 이번 프레임에 그릴 id 를 돌려주고, 없으면 렌더를 예약합니다. `update` 가 예약을 한 번에 하나씩 진행합니다 — 대상 놓기 → 에셋 읽기 → 카메라 맞춤 → 그리기 →
     *          타깃 넘겨받기(`EditorPreviewViewport::takeRenderTarget`). 그림을 CPU 로 읽어 다시 올리지 않는다.
     *          그리는 중에 카드가 화면에서 사라지면 그만두고 예약으로 되돌린다. 할 일이 없으면 씬과 그 렌더러를 놓는다.
     *          그림은 세션 동안만 남는다(유니티 `AssetPreview` 와 같다). 읽지 못했거나 그릴 메시가 없는 에셋은 실패로 남겨 콘텐츠가 바뀔 때까지 다시 해 보지 않는다.
     *          shortcut: `Content/` 의 아무 파일이나 바뀌면 보이는 그림을 모두 다시 그린다, 머티리얼을 끌어 고치는 동안 브라우저가 눈에 띄게 바쁘면 역색인의 의존 목록으로 바뀐 에셋만 고른다.
     *          모든 호출은 UI 스레드에서 합니다.
     */
    class SW_EDITOR_API EditorRenderedThumbnailCache
    {
    public:
        /** @brief 남겨 두는 최대 그림 수입니다. 넘으면 가장 오래 그리지 않은 것부터 놓습니다(텍스처 썸네일 캐시와 같은 수). */
        static constexpr uint32 kCapacity = 64;
        /** @brief 그림 한 변(픽셀)입니다. 언리얼 썸네일의 기본 크기이고, 툴팁 미리보기(160)보다 크다. */
        static constexpr uint32 kImageSide = 256;
        /** @brief 빠진 것 없이 이어서 그려야 하는 프레임 수입니다. 렌더 스레드의 지연과 시간 누적(TAA 지터 여덟 자리)이 앞 대상의 그림을 지우는 만큼이다. */
        static constexpr uint32 kStableFrameCount = 8;

        EditorRenderedThumbnailCache();
        ~EditorRenderedThumbnailCache();
        EditorRenderedThumbnailCache( const EditorRenderedThumbnailCache& )            = delete;
        EditorRenderedThumbnailCache& operator=( const EditorRenderedThumbnailCache& ) = delete;

        /**
         * @brief 예약한 렌더를 한 걸음 진행하고 넘친 그림을 놓습니다. 카드를 그리기 전에 프레임마다 한 번 부릅니다.
         * @param sourceRevision 콘텐츠 변경 번호입니다. 바뀌면 보이는 그림을 다시 그리고(그동안 옛 그림을 보인다), 0(아직 모름)이면 렌더를 시작하지 않습니다.
         */
        void update( uint64 sourceRevision );
        /** @brief @p assetID 를 렌더한 그림의 ImGui 텍스처 id 입니다(정사각). 아직 없으면 렌더를 예약하고 nullptr 입니다. 빈 경로 · `None` 은 예약하지 않습니다. */
        void* findTexture( string_view assetID, EditorThumbnailSubject subject );
        /** @brief 보이는 카드의 렌더가 남았으면 true 입니다. 그동안 패널은 연속 프레임을 청한다. */
        bool hasPendingJobs() const;
        /** @brief 그리던 것을 그만두고 미리보기 씬을 놓습니다. 그린 그림은 남깁니다(창이 접히거나 닫힐 때). */
        void releaseScene();
        /** @brief 그림과 씬을 모두 놓습니다(패널 종료). */
        void clear();

        /** @brief @p manager 의 보이는 메시를 모두 덮는 월드 상자를 @p outBounds 에 담습니다. 읽힌 메시가 하나도 없으면 false 입니다. */
        [[nodiscard]] static bool tryComputeSubjectBounds( const GameObjectManager& manager, AABB& outBounds );

    private:
        /** @brief 썸네일 하나의 단계입니다. */
        enum class EntryState : uint8
        {
            Pending, ///< 렌더를 기다리거나 그리는 중이다(옛 그림이 있으면 그것을 보인다)
            Ready,   ///< 그렸다
            Failed   ///< 그릴 것이 없거나 읽지 못했다
        };

        /** @brief 썸네일 하나입니다. */
        struct Entry
        {
            string                 _assetID; ///< 받은 그대로의 경로. 키는 소문자로 접혀 내장 도형 이름(철자를 가린다)을 찾지 못한다
            uint64                 _lastUsedFrame{ 0 };
            uint64                 _revision{ 0 }; ///< `Ready` · `Failed` 를 정한 때의 콘텐츠 변경 번호
            uint32                 _targetID{ 0 }; ///< 그림이 든 미리보기 타깃(0 이면 그림이 없다)
            EditorThumbnailSubject _subject{};
            EntryState             _state{ EntryState::Pending };
        };

        /** @brief 지금 그리는 에셋입니다. */
        struct Job
        {
            string           _key; ///< `_mapEntry` 의 키
            GameObjectHandle _subject{};
            uint64           _revision{ 0 };
            uint32           _readyFrameCount{ 0 }; ///< 빠진 것 없이 이어서 그린 프레임 수
            bool             _bFramed{ false };     ///< 에셋을 다 읽어 카메라를 맞췄다
        };

        /** @brief 지난 그리기나 이번 그리기에서 카드가 찾았으면 true 입니다. */
        bool isVisible( const Entry& entry ) const { return entry._lastUsedFrame + 1 >= _frame; }
        /** @brief 보이는 예약 가운데 가장 먼저 보인 것을 시작합니다. 대상을 놓지 못한 것은 실패로 남깁니다. */
        void startNextJob();
        /** @brief 그리던 것을 한 걸음 진행합니다. */
        void stepJob();
        /** @brief @p assetID 를 미리보기 씬에 놓고 그 핸들을 돌려줍니다. 놓지 못했으면 빈 핸들입니다. */
        GameObjectHandle spawnSubject( const string& assetID, EditorThumbnailSubject subject );
        /** @brief 그리던 것을 끝냅니다. 그림을 @p state 로 정하고 대상을 지웁니다. `Pending` 이면 그만둔 것이라 그림을 두고 다시 예약합니다. */
        void finishJob( EntryState state );
        /** @brief 이번 프레임에 쓰지 않은 것 가운데 오래된 것부터 용량까지 놓습니다. */
        void evictOverCapacity();
        /** @brief 그림의 렌더 타깃을 놓습니다. */
        static void releaseTarget( Entry& entry );

    private:
        EditorPreviewViewport   _viewport;
        LRUCache<string, Entry> _mapEntry; ///< 경로 → 썸네일(앞이 가장 오래 그리지 않은 것)
        optional<Job>           _job;
        string                  _lookupKey; ///< `findTexture` 가 다시 쓰는 접은 키 버퍼(칸마다 할당하지 않는다)
        uint64                  _sourceRevision;
        uint64                  _frame;
    };
} // namespace sw::editor
