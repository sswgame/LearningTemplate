/**
 * @file MeleeHit.h
 * @brief 근접 타격 판정의 한 길입니다. 칼날(표본점 줄)을 지난 위치에서 지금 위치까지, 그리고 지금 칼날 자체를 쓸어 걸린 오브젝트를 창 하나에 한 번씩 맞힙니다.
 * @details 근접 판정은 이 스윕 하나다. 애니메이션 알림의 `HitWindow`(소켓 두 개가 칼날)와 킷의 `MeleeHitboxComponent`(오브젝트 기준 두 점이 칼날)가
 *          칼날만 다르게 만들어 같은 `MeleeHit::sweep` 을 부른다. 겹침 이벤트로 따로 맞히던 길은 지웠다 — 두 길이 "이미 맞힘" · 공격자 제외 ·
 *          피해 전달을 따로 들고 있으면 한쪽만 고쳐진다(언리얼의 근접 trace 창과 같은 자리다).
 *          서버 권위. 맞음을 전달(맞음 사건 `GameObjectEvents::_hitReceived`)하는 것은 권위가 있는 쪽(혼자 하는 게임 · 서버)뿐이다. 클라이언트는 같은 스윕으로 맞음을 예측해
 *          돌려주기만 하고(타격감 · 기록) 피해를 주지 않는다. 권위는 호출하는 쪽이 `MeleeHitAuthority` 로 반드시 넘긴다(기본값이 없다) — 프로세스의
 *          역할에서 읽는 것은 `getProcessAuthority` 한 곳이다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"
#include "Core/Math/MathUtil.h"
#include "Core/String/Name/hashed_string.h"

#include "Engine/World/Character/Hit/CharacterRayHit.h"
#include "Engine/World/Object/Component/Component.h"

#include "Foundation/Object/GameObjectHandle.h"
#include "Foundation/Reflection/ReflectionEnumMacros.h"

namespace sw
{
    class GameObject;

    /** @brief 근접 판정의 권위입니다. 맞음을 전달할지 정합니다. */
    ENUM()
    enum class MeleeHitAuthority : uint8
    {
        Authority = 0, ///< 혼자 하는 게임이나 서버다. 맞음을 전달한다
        Predicted,     ///< 클라이언트다. 맞음을 찾아 돌려주기만 하고 전달하지 않는다(서버가 정한다)
    };
} // namespace sw

namespace sw
{
    /** @brief 스윕 한 번의 인자입니다. 칼날 모양(반지름)과 맞음의 값(피해, 충격량, 이름)을 담습니다. */
    struct MeleeHitParams
    {
        hashed_string _kind{};                            ///< 맞음의 이름이다(`HitInfo::_kind`, 알림 이름 등)
        float32       _radius{ 0.0f };                    ///< 칼날 두께다. 0 이면 광선이다
        float32       _damage{ 0.0f };                    ///< 기본 피해다
        float32       _impulse{ 0.0f };                   ///< 맞은 바디에 줄 충격량이다
        uint32        _layerMask{ MathUtil::kMaxUInt32 }; ///< 볼 레이어 비트다
        uint32        _step{ 0 };                         ///< 때린 쪽의 걸음 번호다(네트 조종이면 입력 틱) — 장부가 주장을 이 번호로 맞춘다. 네트가 아니면 0
        bool          _bIs2D{ false };                    ///< 2D 물리 씬을 쓸면 true 다
    };
} // namespace sw

namespace sw
{
    struct MeleeSweepScratch;

    /** @brief 스윕이 찾은 맞음 하나입니다. */
    struct SW_API MeleeHit
    {
        GameObjectHandle _target{};
        HitInfo          _hit{};

        // 근접 판정 도우미입니다(전부 static, 게임 스레드에서 틱 밖에서 부릅니다 — 물리 질의와 맞음 사건이 틱 밖의 일입니다).
        /**
         * @brief 이 프로세스의 근접 판정 권위입니다. 네트워크 세션이 클라이언트면 `Predicted`, 아니면(세션 없음 · 서버) `Authority` 입니다.
         * @details 서버와 클라이언트는 다른 프로세스다(에디터의 멀티플레이 실행도 자식 프로세스를 띄운다). 세션 서비스가 묶이지 않은 프로세스(단위 테스트,
         *          도구)는 세션이 없는 것이라 혼자 하는 게임과 같다.
         */
        static MeleeHitAuthority getProcessAuthority();
        /** @brief 두 점 사이 칼날의 표본점(양 끝 포함, @p sampleCount 는 2 이상)을 @p outListPoint 에 채웁니다(지운 뒤). */
        static void makeBlade( const float3& pointA, const float3& pointB, uint32 sampleCount, vector<float3>& outListPoint );
        /**
         * @brief 칼날이 쓴 토막을 @p visit( from, to ) 로 차례로 넘깁니다. 표본점마다 지난 → 지금 토막(두 줄 길이가 같을 때만, 창의 첫 프레임은 지난 칼날이 없다), 이어 지금 칼날(첫 점 → 끝 점)입니다.
         * @details 스윕(`sweep`)과 서버 장부(`MeleeSweepHistory`)의 확인이 같은 토막을 봐야 예측과 판정이 갈리지 않는다 — 열거 규칙은 여기 하나다.
         */
        template <typename TVisit>
        static void forEachBladeSegment( vector_reference<const float3> listPrevious, vector_reference<const float3> listCurrent, TVisit&& visit )
        {
            if ( listPrevious.size() == listCurrent.size() )
            {
                for ( size_t pointIndex = 0; pointIndex < listCurrent.size(); ++pointIndex )
                {
                    visit( listPrevious[pointIndex], listCurrent[pointIndex] );
                }
            }
            if ( listCurrent.size() >= 2 )
                visit( listCurrent.front(), listCurrent.back() );
        }
        /**
         * @brief 칼날을 쓸어 새로 맞은 오브젝트를 @p inoutScratch 의 `_listHit` 에 채우고(먼저 지운다), @p authority 가 `Authority` 면 맞음을 전달합니다.
         * @details `forEachBladeSegment` 의 토막마다 `CharacterRayHit::sweepAll` 로 쓴다. 공격자와 그 아래 오브젝트, @p inoutListHitTarget 에 이미 있는 오브젝트는 건너뛰고, 새로 맞은 것은
         *          거기에 더한다(창 하나에 오브젝트 하나는 한 번). 맞음의 때린 쪽은 @p attacker 이다. 전달은 모든 토막을 쓴 뒤에 한다 — 받는 쪽이 오브젝트를
         *          만들고 지워도 스윕이 보던 목록이 흔들리지 않는다.
         * @return 새로 맞은 오브젝트 수입니다.
         */
        static uint32 sweep( GameObject& attacker, vector_reference<const float3> listPrevious, vector_reference<const float3> listCurrent, const MeleeHitParams& params,
                             MeleeHitAuthority authority, vector<GameObjectHandle>& inoutListHitTarget, MeleeSweepScratch& inoutScratch );
    };

    /**
     * @brief `MeleeHit::sweep` 의 그릇입니다. 틱마다 휘두르는 쪽(컴포넌트 · 알림 상태)이 하나를 멤버로 쥐고 넘겨 지역 벡터 할당을 없앱니다.
     * @details `sweep` 이 시작할 때 `_listHit` 를 지우고 새로 맞은 것을 채운다(결과는 `_listHit` 에서 읽는다). 맞음 전달(`deliverHit`)이 같은 쪽 스윕을 다시 부르면 이 그릇이 덮이므로
     *          한 그릇은 한 주인의 스윕 하나에만 쓴다.
     */
    struct MeleeSweepScratch
    {
        CharacterSweepScratch   _cast{};
        vector<CharacterRayHit> _listRayHit{};
        vector<MeleeHit>        _listHit{};
    };
} // namespace sw
