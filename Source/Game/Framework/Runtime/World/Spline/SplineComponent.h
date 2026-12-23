/**
 * @file SplineComponent.h
 * @brief 씬에 놓는 스플라인입니다. 조절점(소유 오브젝트 로컬)을 저장하고 `SplinePath` 를 제공합니다. 무버, 카메라 레일, 길이 같은 곡선을 읽습니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"

#include "Engine/Data/Serialization/Serializer/StateIO.h"
#include "Engine/World/Object/Component/DeferredStateRestore.h"
#include "Engine/World/Object/Component/SceneComponent.h"

#include "Game/Framework/Runtime/World/Spline/SplinePath.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    /**
     * @class SplineComponent
     * @brief 조절점은 이 컴포넌트(씬 컴포넌트) 기준 로컬 좌표입니다. 플레이가 시작되면 그 순간의 월드 변환으로 월드 곡선을 굳힙니다
     *        (`getWorldPath`). 곡선을 단 오브젝트가 그 곡선을 따라 움직여도(발판 하나짜리 프리팹) 길이 같이 움직이지 않습니다.
     * @details 틱하지 않습니다. 값을 바꾸면(`setControlPoints`, 에디터 편집) 로컬 곡선을 다시 만들고, 플레이 중이면 월드 곡선도 지금 변환으로 다시 고정합니다.
     */
    REFLECT( Category = "Gimmick", DisplayName = "Spline", Tooltip = "Catmull-Rom / Bezier / linear path in owner space, arc-length parameterized" )
    class SW_GAME_API SplineComponent : public SceneComponent
    {
    public:
        REFLECT_BODY();
        SW_REGISTERED_COMPONENT( SplineComponent );

        /** @brief 굳힌 월드 조절점(상태 칸)을 코덱 상태로도 싣는다. 시작이 지금 변환으로 굳힌 뒤 열기가 읽은 점으로 덮는다(`StateIO::reflected`). */
        static constexpr bool kStateBytesRoot = true;

        explicit SplineComponent( GameObject& owner );
        ~SplineComponent() override = default;

        void onBeginPlay() override;
        void onEndPlay() override;
        void onPostLoad() override;
        /** @brief 읽은 굳힌 점으로 월드 곡선을 다시 세운다. 조절점 수와 맞지 않거나 읽기를 거절했으면 지금 변환으로 굳힌다. */
        void onStateApplied( bool bRestored ) override;
        SW_DECLARE_STATE_IO_OR_REVERT();
        /** @brief 받은 상태는 시작이 지금 변환으로 굳힌 뒤에 연다. 언리얼 BeginPlay 뒤 리플레이 스트림 적용, 유니티 `OnAfterDeserialize` 자리다. */
        SW_DEFERRED_STATE_RESTORE( _restore );
        void onPropertyChanged( hashed_string propertyName ) override;

        /** @brief 조절점, 방식, 닫힘을 한 번에 바꾸고 곡선을 다시 만듭니다. */
        void setControlPoints( const vector<float3>& listControlPoint, SplineKind type, bool bClosed );
        /** @brief 월드 곡선을 옮긴 자리에서 다시 굽습니다(레일 · 강이 읽는다). */
        void onWorldOriginShifted( const float3& delta ) override;
        /** @brief 지금 소유자의 월드 변환으로 월드 곡선을 다시 굳힙니다. */
        void bakeWorldPath();

        const vector<float3>& getControlPoints() const { return _listControlPoint; }
        /** @brief 호 길이 표의 구간마다 표본 수입니다(같은 곡선을 다른 좌표계로 다시 세울 때 쓴다). */
        int32 getSamplesPerSegment() const { return _samplesPerSegment; }
        /** @brief 소유자 로컬 곡선입니다. */
        const SplinePath& getLocalPath() const { return _localPath; }
        /** @brief 고정한 월드 곡선입니다. 플레이 전이면 마지막으로 고정한 것입니다(`bakeWorldPath`). */
        const SplinePath& getWorldPath() const { return _worldPath; }
        /**
         * @brief 월드 곡선을 다시 굳힐 때마다 오르는 번호입니다. 곡선을 읽어 가는 쪽(`SplineRiverPathComponent`)이 마지막으로 읽은 번호와 견주어 편집을 안다 — 이벤트를 두지 않는다.
         */
        uint32 getPathRevision() const { return _pathRevision; }

    private:
        void rebuildLocalPath();
        /** @brief 굳혀 둔 월드 조절점이 조절점 수와 맞으면 그 점으로 월드 곡선을 세우고 true 입니다. 아니면 false 이고 부르는 쪽이 지금 변환으로 굳힌다. */
        bool restoreBakedWorldPath();

    private:
        PROPERTY( Category = "Spline", DisplayName = "Control Points", Tooltip = "Owner-local points; Bezier uses [anchor, handle, handle, anchor, ...]", Units = m, Meta = "Shape=Points,ShapeScale=Transform" )
        vector<float3> _listControlPoint{};
        PROPERTY( Category = "Spline", DisplayName = "Samples Per Segment", Min = 1, Tooltip = "Arc-length table density" )
        int32 _samplesPerSegment{ 16 };
        PROPERTY( Category = "Spline", DisplayName = "Type" )
        SplineKind _type{ SplineKind::CatmullRom };
        PROPERTY( Category = "Spline", DisplayName = "Closed", Tooltip = "Loop back from the last point to the first" )
        uint8 _bClosed : 1;
        /** @brief 마지막으로 굳힌 월드 조절점입니다. 되살린 곡선(스냅숏 · 리플레이 키)은 지금 변환으로 다시 굳히지 않고 이 점으로 세운다 — 곡선을 단 오브젝트가 곡선을 따라 움직였으면 지금 자리에서 굳힌 길이 그만큼 어긋났다. */
        PROPERTY( RuntimeState )
        vector<float3> _listBakedWorldPoint{};

        PROPERTY( Transient )
        SplinePath _localPath;
        PROPERTY( Transient )
        SplinePath _worldPath;
        PROPERTY( CustomState )
        DeferredStateRestore _restore; ///< 시작 전에 받은 상태
        PROPERTY( Transient )
        uint32 _pathRevision;
    };
} // namespace sw
