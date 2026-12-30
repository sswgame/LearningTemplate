/**
 * @file SceneViewSet.h
 * @brief 씬이 이번 프레임에 그리는 화면 뷰의 카메라 목록 · 곧 볼 카메라 · 틱 전에 떠 둔 시점입니다.
 * @details 스트리밍 원점 · 오디오 리스너 · LOD 처럼 시야를 따라가는 서비스가 씬을 몰라도 매니저에서 읽는다(`GameObjectManager::getViews`).
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"

#include "Engine/World/Object/GameObject/ComponentHandle.h"

namespace sw
{
    class CameraComponent;
    class GameObjectManager;

    /**
     * @class SceneViewSet
     * @brief 화면 뷰의 카메라 목록입니다. 첫 칸이 주 화면입니다.
     * @details 카메라는 핸들로 들고 읽을 때마다 푼다 — 씬을 거치지 않고 매니저를 돌리는 자리(리플레이 키 복원 뒤 재생 틱)에서 카메라가 다시 지어지면 날 포인터는 사라진 객체를 가리켰다.
     */
    class SW_API SceneViewSet
    {
    public:
        explicit SceneViewSet( const GameObjectManager& manager );
        SceneViewSet( const SceneViewSet& )            = delete;
        SceneViewSet& operator=( const SceneViewSet& ) = delete;

        /**
         * @brief 이번 프레임의 화면 뷰 목록을 모읍니다(씬이 매니저의 `update` 전에 부른다).
         * @details 첫 칸은 주 화면 카메라 @p pPrimary 이고, 뒤는 화면 사각형에 그리는 켜진 카메라(분할 화면 · PiP)를 우선순위 순으로 둡니다. @p pPrimary 가 없으면 목록이 빕니다.
         *          렌더 텍스처 캡처는 화면이 아니라 넣지 않습니다(언리얼 World Partition 의 자동 스트리밍 소스도 플레이어 화면이다).
         */
        void collect( const CameraComponent* pPrimary );
        /** @brief 이번 프레임의 화면 뷰 수입니다. */
        uint32 getCount() const { return static_cast<uint32>( _listCamera.size() ); }
        /** @brief @p index 번째 화면 뷰의 카메라입니다. 범위 밖이거나 사라졌으면 nullptr 입니다. */
        const CameraComponent* findCamera( uint32 index ) const;
        /** @brief 이번 프레임의 주 화면 카메라입니다. 없거나 사라졌으면 nullptr 입니다. */
        const CameraComponent* findPrimaryCamera() const { return findCamera( 0 ); }
        /**
         * @brief 곧 볼 화면 카메라(컷 프리롤 — 시퀀서의 다음 컷)를 올립니다. nullptr 이면 지웁니다. 화면 뷰가 아니라 `getCount` 에 들지 않습니다.
         * @details 읽는 쪽은 컷 전에 미리 준비하는 것(지형 · 씬 스트리밍 원점)입니다. 칸은 씬에 하나라 넣은 쪽이 지운다(카메라 매니저). 다음 `collect` 에도 남습니다.
         */
        void setPendingCamera( const CameraComponent* pCamera );
        /** @brief `setPendingCamera` 로 올린 카메라입니다. 없거나 사라졌으면 nullptr 입니다. */
        const CameraComponent* findPendingCamera() const;
        /**
         * @brief 이번 `update` 가 틱 전에 떠 둔 시점(자리와 앞 방향)입니다. 카메라가 없었으면 false 입니다. 병렬 틱 안에서 읽어도 됩니다.
         * @details LOD · 날씨처럼 시야를 따라가는 것이 읽는다. 틱 중에 카메라 컴포넌트를 찾으면 카메라를 틱하는 워커와 겹친다(언리얼 스트리밍도 지난 프레임의 뷰 자리를 읽는다).
         */
        [[nodiscard]] bool tryGetPose( float3& outPosition, float3& outForward ) const;

    private:
        friend class GameObjectManager; // 시점을 뜨는 때는 매니저의 프레임 단계가 정한다

        /** @brief 시점을 떠 둡니다 — 주 화면 카메라, 없으면 게임 카메라, 그것도 없으면 등록된 첫 카메라. 게임 스레드, 틱 전. */
        void                   capturePose();
        const CameraComponent* resolveCamera( ComponentHandle camera ) const;

    private:
        const GameObjectManager& _manager;
        vector<ComponentHandle>  _listCamera;    ///< 화면 뷰 카메라. 첫 칸이 주 화면
        ComponentHandle          _pendingCamera; ///< 곧 볼 카메라. 없으면 빈 핸들
        float3                   _position;      ///< `capturePose` 가 뜬 시점
        float3                   _forward;
        uint8                    _bHasPose : 1; ///< 시점이 채워졌다
    };
} // namespace sw
