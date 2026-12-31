/**
 * @file RealtimeReflectionCapture.h
 * @brief 실시간 반사 프로브(`ReflectionProbeComponent::isRealtime`)의 둘레를 게임이 도는 동안 다시 찍어 데이터를 갈아 끼웁니다(게임 스레드).
 * @details 찍는 뷰는 엔진 전체에 하나이고 한 번에 한 면만 난다. 프로브가 여럿이면 번호 차례로 돌아가며 찍는다 - 프로브 수가 늘어도 프레임마다 드는 비용은 뷰 하나이고, 대신 한 바퀴가 길어진다
 *          (유니티 Realtime 프로브의 Individual Faces, 언리얼 Real Time Capture 의 Time Slice 자리). 면 하나는 그리기 → 되읽기(`FrameViewCapture`) → 다음 면이고, 여섯이 모이면 접기를
 *          워커가 한다(`ReflectionProbeFaceSet::makeProbeData`, 에디터 베이크와 같은 함수). 거칠기 단계 거르기는 GPU 다(reflection_filter.hlsl). 프레임은 어느 단계도 기다리지 않는다.
 *          프로브 자신의 지난 반사도 찍힌 그림에 들어 있어 거울끼리의 되비침이 바퀴마다 한 번씩 쌓인다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Base/atomic.h"
#include "Core/Container/string.h"
#include "Core/Math/VectorMath.h"
#include "Core/Memory/Memory.h"

#include "Engine/Rendering/Graphics/Lighting/ReflectionProbeAsset.h"
#include "Engine/Rendering/Graphics/Lighting/ReflectionProbeFaceSet.h"
#include "Engine/World/Object/GameObject/Tick/FrameJob.h"

namespace sw
{
    struct FrameViewCaptureResult;
    struct RenderViewRequest;

    class FrameViewCaptureMailbox;
    class GameObjectManager;
    class ReflectionProbeComponent;

    /** @class RealtimeReflectionCapture @brief 파일 머리말 참고. `RenderPacketViewSetup` 이 소유합니다. */
    class SW_API RealtimeReflectionCapture
    {
    public:
        /// @brief 찍는 뷰의 id 입니다. 컴포넌트 번호는 0 부터 커지므로 겹치지 않는다.
        static constexpr uint64 kViewID = ~uint64{ 0 };

        RealtimeReflectionCapture();
        ~RealtimeReflectionCapture();
        RealtimeReflectionCapture( const RealtimeReflectionCapture& )            = delete;
        RealtimeReflectionCapture& operator=( const RealtimeReflectionCapture& ) = delete;

        /**
         * @brief 지난 프레임까지 온 결과를 거두고, 이번 프레임에 실을 찍는 뷰를 @p outRequest 에 채웁니다.
         * @param mailbox 렌더러가 되읽은 그림을 올리는 곳(`FrameRenderer::getViewCaptureMailbox`)
         * @param mipCount 거르기 원본의 밉 수 상한(`RenderSettings::_reflectionProbeFilterMipCount`)
         * @return 켠 프로브가 없으면 false 입니다 - 뷰를 싣지 않으면 렌더러가 그 풀을 놓는다.
         */
        [[nodiscard]] bool update( GameObjectManager& manager, FrameViewCaptureMailbox& mailbox, uint32 mipCount, RenderViewRequest& outRequest );
        /** @brief 지금까지 데이터를 갈아 끼운 횟수입니다(감시 값 `Render.RealtimeReflectionUpdates`). */
        uint32 getUpdateCount() const { return _updateCount; }

    private:
        /** @brief 워커에 넘기는 입력입니다. 씬을 가리키지 않는다. */
        struct FilterInput
        {
            ReflectionProbeFaceSet   _faceSet{};
            shared_ptr<atomic<bool>> _pFinished{}; ///< 본문이 끝에 세운다 - 게임 스레드가 기다리지 않고 묻는다
        };
        struct FilterOutput
        {
            ReflectionProbeAsset _data{};
            string               _error{}; ///< 비었으면 성공이다
        };
        static void filterFaces( const FilterInput& input, FilterOutput& outOutput );

        /** @brief 도는 접기가 끝났으면 프로브에 넘기고 다음 바퀴를 시작할 수 있게 합니다. */
        void applyFilteredFaces( GameObjectManager& manager );
        /** @brief 온 면을 담고 다음 면으로 넘어갑니다. 여섯이 모이면 접기를 넘깁니다. */
        void storeFace( FrameViewCaptureResult&& result );
        /** @brief 지금 찍는 프로브입니다. 사라졌거나 꺼졌으면 nullptr 입니다. */
        ReflectionProbeComponent* findCurrentProbe( const GameObjectManager& manager ) const;
        /** @brief 지금 프로브 다음 번호의 켠 프로브입니다. 끝이면 처음으로 돌아간다. 하나도 없으면 nullptr 입니다. */
        ReflectionProbeComponent* findNextProbe( const GameObjectManager& manager ) const;
        /** @brief 지금 면의 카메라로 @p outRequest 를 채웁니다. */
        void fillRequest( RenderViewRequest& outRequest ) const;

    private:
        SnapshotFrameJob<FilterInput, FilterOutput> _filterJob;
        ReflectionProbeFaceSet                      _faceSet;     ///< 찍는 중인 면들
        double3                                     _cycleOrigin; ///< 이 바퀴를 시작한 때의 월드 원점. 원점이 옮겨지면 면의 카메라가 어긋나 처음부터 찍는다
        uint64                                      _probeID;     ///< 찍는 중인 프로브의 컴포넌트 번호(0 = 없음). 씬끼리 겹치지 않는다
        uint64                                      _serial;      ///< 지금 면의 그림 번호(`RenderViewRequest::_captureSerial`)
        uint32                                      _faceIndex;   ///< 찍을 면. `ReflectionProbeAsset::kFaceCount` 면 바퀴가 끝났다
        uint32                                      _updateCount;
    };
} // namespace sw
