/**
 * @file DebugDrawQueueSubsystem.h
 * @brief CPU 디버그 프리미티브 큐(선, 구, 상자, 화살표, 글자)입니다. GPU 즉시 드로우가 아닙니다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Concurrency/mutex.h"
#include "Core/Container/string.h"
#include "Core/Container/unordered_set.h"
#include "Core/Container/vector.h"
#include "Core/Math/VectorMath.h"
#include "Core/String/Name/hashed_string.h"
#include "Core/Subsystem/SubsystemSlot.h"
#include "Core/Subsystem/ToolState.h"
#include "Core/Time/Countdown.h"
#include "Core/Time/Duration.h"

#include "Engine/Rendering/Graphics/DebugDraw/IDebugDrawQueue.h"
#include "Engine/Rendering/Graphics/View/SceneViewQuery.h"

#include "Foundation/Reflection/ReflectionMacros.h"

namespace sw
{
    struct AbsolutePosition;
    struct WorldOrigin;
    struct quaternion;

    /// @brief 디버그 선입니다(시작, 끝, 색, 남은 시간, 카테고리). 상자와 화살표도 넣을 때 선으로 펼쳐집니다.
    struct DebugLine
    {
        float3        _from{};
        float3        _to{};
        float4        _color{ 1.0f, 1.0f, 1.0f, 1.0f };
        hashed_string _category{};
        Countdown     _lifetime{}; ///< 남은 시간(장면 시간 — 멈추면 선다)
    };

    /// @brief 디버그 구입니다(중심, 반지름, 색, 남은 시간, 카테고리).
    struct DebugSphere
    {
        float3        _center{};
        float32       _radius{ 1.0f };
        float4        _color{ 1.0f, 1.0f, 1.0f, 1.0f };
        hashed_string _category{};
        Countdown     _lifetime{}; ///< 남은 시간(장면 시간 — 멈추면 선다)
    };

    /**
     * @class DebugDrawQueueSubsystem
     * @brief 디버그 지오메트리 큐입니다. 게임 코드가 채우고 에디터 씬 뷰(`debug_draw` 시각화)가, `-gv_debugDrawGameView=1`(게임 뷰 툴바 단추)이면 게임 화면 위에도 캔버스로 그립니다(`DebugDrawCanvasOverlay`).
     * @details - 보이는 목록은 프레임 끝에 확정됩니다(`endFrame`). 그 프레임에 넣은 것은 게임 업데이트와 씬 틱 어디서 넣었든 다음 에디터
     *            프레임에 모두 보입니다. 그리는 쪽은 `getVisible*` 만 읽습니다.
     *          - 지속 시간: 0 이면 한 프레임, 그보다 크면 그 시간(초) 동안 남습니다. 흐르는 시간은 `endFrame` 의 델타입니다.
     *            씬을 틱하지 않은 프레임(에디터 일시정지)은 델타가 0 이라 보이던 것이 그대로 남습니다.
     *          - 카테고리: 비우면 `Default` 입니다. 끈 카테고리는 보이는 목록에서 빠집니다(남은 시간은 그대로 흐릅니다).
     *          - 가림: 기본은 장면에 가려진 도형도 보인다. 카테고리마다 가려지게 할 수 있다(`setCategoryOccluded` — 언리얼 `DrawDebugLine` 의 DepthPriority, 유니티 `Debug.DrawLine` 의 depthTest).
     *            도형마다 받지 않는 까닭은 넣는 코드를 고치지 않고 보는 쪽이 고르게 하려는 것이다.
     *          - 넣기는 어느 스레드에서 해도 됩니다(병렬 onTick). `endFrame` 과 `getVisible*` 는 게임 스레드에서만 부릅니다.
     *          - 자리: `float3` 는 씬 자리(월드 원점 기준 로컬)다. 시뮬레이션 · 격자 · 서버 · 기록의 절대 자리는 `AbsolutePosition` 과 원점을 받는 오버로드로 넣는다 —
     *            큐가 그 자리에서 옮긴다(절대 자리는 `float3` 로 바뀌지 않으므로 원점을 빼는 것을 잊을 수 없다). 남은 도형은 원점이 옮겨질 때 함께 옮긴다(`applyWorldOffset`).
     *          - 2D 는 Z 가 같은 평면의 도형입니다. 반 크기 중 0 인 축이 있는 상자는 사각형 하나(선 넷)로 펼칩니다.
     */
    REFLECT( DevReflect )
    class SW_DEV_TOOLS_API DebugDrawQueueSubsystem : public Subsystem
    {
    public:
        /// @brief 월드 위치에 붙는 디버그 글자입니다.
        struct Text
        {
            float4        _color{ 1.0f, 1.0f, 1.0f, 1.0f };
            string        _text{};
            float3        _position{};
            hashed_string _category{};
            Countdown     _lifetime{}; ///< 남은 시간(장면 시간 — 멈추면 선다)
        };

        /// @brief 게임 화면에 고정된 글 한 줄입니다.
        struct ScreenMessage
        {
            float4        _color{ 1.0f, 1.0f, 1.0f, 1.0f };
            string        _text{};
            hashed_string _key{}; ///< 같은 키로 다시 띄우면 이 줄을 바꾼다. 비면 늘 새 줄이다
            hashed_string _category{};
            Countdown     _lifetime{}; ///< 남은 시간(장면 시간 — 멈추면 선다)
        };

        REFLECT_BODY( DevReflect );
        static constexpr SubsystemSimulationState kSimulationState = SubsystemSimulationState::presentation(); ///< 키에 싣지 않는다: 디버그 그리기
        /** @brief 서브시스템 이름입니다. 초기화하거나 종료할 것이 없고, 수명만 컬렉션이 정합니다. 서비스 범위는 엔진 범위보다 먼저 생성되고 나중에 사라집니다. */
        SW_SUBSYSTEM_NAME( "DebugDraw", MemoryTag::RenderCPU );

        void        resetGameInstanceState( GameInstanceBoundary boundary ) override;
        const utf8* findGameInstanceStateName() const override;

        /** @brief 카테고리를 주지 않은 도형의 카테고리 이름입니다. */
        static constexpr const utf8* kDefaultCategoryName = "Default";
        /** @brief 화면 고정 메시지의 카테고리 이름입니다. 끄면 메시지가 모두 숨는다. */
        static constexpr const utf8* kScreenMessageCategoryName = "ScreenMessage";
        /** @brief 화살표 머리 길이가 화살표 길이에서 차지하는 비율입니다. */
        static constexpr float32 kArrowHeadRatio = 0.2f;
        /** @brief 구 하나를 그리는 원(XY, XZ, YZ 대원) 하나의 선분 수입니다. */
        static constexpr uint32 kSphereCircleSegmentCount = 24;

        /** @brief 빈 디버그 드로우 큐로 만듭니다. */
        DebugDrawQueueSubsystem();

        /** @brief 구를 예약합니다. 2D 뷰에서는 XY 평면의 원 하나로 그려집니다. */
        void drawSphere( const float3& center, float32 radius, const float4& color, Duration durationSeconds = Duration::zero(), const hashed_string& category = {} );
        /** @brief 축 정렬 상자를 선 열두 개로 예약합니다. 반 크기 중 0 인 축이 있으면 사각형(선 넷)입니다. */
        void drawBox( const float3& center, const float3& halfExtent, const float4& color, Duration durationSeconds = Duration::zero(), const hashed_string& category = {} );
        /**
         * @brief 화살표(몸통 선과 머리 선 넷)를 예약합니다.
         * @details 머리의 한 쌍은 XY 평면 안에 있어 2D 뷰에서도 화살촉으로 보입니다. 길이가 0 이면 아무것도 넣지 않습니다.
         */
        void drawArrow( const float3& from, const float3& to, const float4& color, Duration durationSeconds = Duration::zero(), const hashed_string& category = {} );
        /** @brief 월드 위치에 글자를 예약합니다. */
        void drawText( const float3& position, string_view text, const float4& color, Duration durationSeconds = Duration::zero(), const hashed_string& category = {} );
        /**
         * @brief 게임 화면 왼쪽에 고정된 글 한 줄을 띄웁니다. 도형과 달리 `gv_debugDrawGameView` 가 꺼져 있어도 보입니다(`DebugDrawCanvasOverlay`).
         * @param key 같은 키의 줄이 남아 있으면 글 · 색 · 시간을 바꿉니다(프레임마다 띄워도 한 줄). 비면 늘 새 줄입니다.
         */
        void showScreenMessage( const hashed_string& key, string_view text, const float4& color, Duration durationSeconds );

        /** @brief 절대 자리의 선을 @p origin 으로 옮겨 예약합니다. */
        void drawLine( const WorldOrigin& origin, const AbsolutePosition& from, const AbsolutePosition& to, const float4& color, Duration durationSeconds = Duration::zero(), const hashed_string& category = {} );
        /** @brief 절대 자리의 구를 @p origin 으로 옮겨 예약합니다. */
        void drawSphere( const WorldOrigin& origin, const AbsolutePosition& center, float32 radius, const float4& color, Duration durationSeconds = Duration::zero(), const hashed_string& category = {} );
        /** @brief 절대 자리의 축 정렬 상자를 @p origin 으로 옮겨 예약합니다. */
        void drawBox( const WorldOrigin& origin, const AbsolutePosition& center, const float3& halfExtent, const float4& color, Duration durationSeconds = Duration::zero(), const hashed_string& category = {} );
        /** @brief 절대 자리의 회전한 상자를 @p origin 으로 옮겨 예약합니다. */
        void drawOrientedBox( const WorldOrigin& origin, const AbsolutePosition& center, const float3& halfExtent, const quaternion& rotation, const float4& color, Duration durationSeconds = Duration::zero(),
                              const hashed_string& category = {} );
        /** @brief 절대 자리의 화살표를 @p origin 으로 옮겨 예약합니다. */
        void drawArrow( const WorldOrigin& origin, const AbsolutePosition& from, const AbsolutePosition& to, const float4& color, Duration durationSeconds = Duration::zero(), const hashed_string& category = {} );
        /** @brief 절대 자리의 글자를 @p origin 으로 옮겨 예약합니다. */
        void drawText( const WorldOrigin& origin, const AbsolutePosition& position, string_view text, const float4& color, Duration durationSeconds = Duration::zero(), const hashed_string& category = {} );

        /** @brief 카테고리를 켜거나 끕니다. 처음 보는 이름이면 목록에 더합니다. */
        void setCategoryEnabled( const hashed_string& category, bool bEnabled );
        /** @brief 카테고리가 켜져 있으면 true 입니다(처음 보는 이름은 켜짐). */
        bool isCategoryEnabled( const hashed_string& category ) const;
        /** @brief 카테고리의 도형을 장면에 가려지게 할지 정합니다. 처음 보는 이름이면 목록에 더하고, 정하지 않은 카테고리는 가려진 것도 보입니다. */
        void setCategoryOccluded( const hashed_string& category, bool bOccluded );
        /** @brief 장면에 가려지게 한 카테고리입니다. 그리는 쪽(`DebugDrawOcclusion`)이 프레임마다 받는다. */
        unordered_set<hashed_string> getOccludedCategories() const;
        /** @brief 지금까지 본 카테고리 이름을 사전순으로 채웁니다(토글 UI 용). */
        void collectCategories( vector<hashed_string>& outListCategory ) const;

        /** @brief 지난 `endFrame` 이 확정한 글자 목록입니다. */
        const vector<Text>& getVisibleTexts() const { return _listVisibleText; }
        /** @brief 지난 `endFrame` 이 확정한 화면 고정 메시지입니다. 띄운 차례이고, 바꾼 줄은 제자리에 있다. */
        const vector<ScreenMessage>& getVisibleScreenMessages() const { return _listVisibleScreenMessage; }
        /**
         * @brief 보이는 선과 구를 선분으로 이어 붙입니다. 구는 축마다 대원 하나(`kSphereCircleSegmentCount` 개의 선분), 2D 뷰(@p dimension 이 `Flat2D`)면 XY 원 하나입니다.
         * @details 에디터 씬 뷰(`debug_draw` 시각화)와 게임 뷰 겹치기(`DebugDrawCanvasOverlay`)가 이 한 규칙으로 그린다. @p outListLine 을 비우지 않고 뒤에 붙인다.
         */
        void appendVisibleSegments( ViewDimension dimension, vector<DebugLine>& outListLine ) const;
        /** @brief 엔진 창구(`IDebugDrawQueue` — 엔진 루프 · 원점 이동 · HUD 범주 · 물리 · 내비 선이 넣는다)로 이 큐를 봅니다. 등록이 이것을 그 칸에 건다. */
        IDebugDrawQueue& getEngineDebugDrawQueue() { return _engineDebugDrawQueue; }

    private:
        /** @brief 엔진 창구 구현입니다 — 이 큐로 넘겨 주기만 한다(다중 상속 대신 멤버로 건다, `GameAutoplaySubsystem` 과 같은 꼴). */
        class EngineDebugDrawQueue final : public IDebugDrawQueue
        {
        public:
            explicit EngineDebugDrawQueue( DebugDrawQueueSubsystem& owner )
                : _owner{ owner }
            {
            }

            void drawLine( const float3& from, const float3& to, const float4& color, Duration durationSeconds, const hashed_string& category ) override
            {
                _owner.drawLocalLine( from, to, color, durationSeconds, category );
            }
            void drawSphere( const float3& center, float32 radius, const float4& color, Duration durationSeconds, const hashed_string& category ) override
            {
                _owner.drawSphere( center, radius, color, durationSeconds, category );
            }
            void drawBox( const float3& center, const float3& halfExtent, const float4& color, Duration durationSeconds, const hashed_string& category ) override
            {
                _owner.drawBox( center, halfExtent, color, durationSeconds, category );
            }
            void drawArrow( const float3& from, const float3& to, const float4& color, Duration durationSeconds, const hashed_string& category ) override
            {
                _owner.drawArrow( from, to, color, durationSeconds, category );
            }
            void drawText( const float3& position, string_view text, const float4& color, Duration durationSeconds, const hashed_string& category ) override
            {
                _owner.drawText( position, text, color, durationSeconds, category );
            }
            void showScreenMessage( const hashed_string& key, string_view text, const float4& color, Duration durationSeconds ) override
            {
                _owner.showScreenMessage( key, text, color, durationSeconds );
            }
            void endFrame( GameSeconds deltaTime ) override { _owner.endFrame( deltaTime ); }
            void applyWorldOffset( const float3& delta ) override { _owner.applyWorldOffset( delta ); }

        private:
            DebugDrawQueueSubsystem& _owner;
        };

    private:
        /** @brief 빈 카테고리를 기본 이름으로 바꾸고 목록에 등록합니다. 잠근 채 부릅니다. */
        hashed_string registerCategoryLocked( const hashed_string& category ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 선 하나를 잠근 채 넣습니다. 길이가 0 인 선은 넣지 않습니다. */
        void addLineLocked( const float3& from, const float3& to, const float4& color, Duration durationSeconds, const hashed_string& category ) SW_REQUIRES_LOCK( _mutex );
        /** @brief 잠근 채 카테고리 켜짐을 읽습니다. */
        bool isCategoryEnabledLocked( const hashed_string& category ) const SW_REQUIRES_LOCK( _mutex );
        /**
         * @brief 이번 프레임에 넣은 것과 아직 남은 것을 보이는 목록으로 확정하고, 시간을 흘려 끝난 것을 뺍니다. 프레임마다 한 번 부릅니다.
         * @param deltaTime 씬이 흘린 게임 시간. 0 이면(일시정지) 시간이 흐르지 않아 남은 것을 빼지 않습니다. 다만 이번 프레임에 한 프레임짜리를 다시 넣은 카테고리는 앞 프레임의 한 프레임짜리를 바꿔 낀다.
         */
        FUNCTION( TestCallable )
        void endFrame( GameSeconds deltaTime );
        /** @brief 선을 예약합니다. */
        FUNCTION( TestCallable )
        void drawLocalLine( const float3& from, const float3& to, const float4& color, Duration durationSeconds = Duration::zero(), const hashed_string& category = {} );

        /** @brief 회전한 상자를 예약합니다. */
        FUNCTION( TestCallable )
        void drawLocalOrientedBox( const float3& center, const float3& halfExtent, const quaternion& rotation, const float4& color, Duration durationSeconds = Duration::zero(),
                                   const hashed_string& category = {} );

        /** @brief 남은 도형과 보이는 도형을 @p delta 만큼 옮깁니다(월드 원점이 옮겨졌을 때 — 게임 스레드). 지속 시간이 긴 도형이 옛 자리에 남지 않게 한다. */
        FUNCTION( TestCallable )
        void applyWorldOffset( const float3& delta );
        /** @brief 남은 것과 보이는 것을 모두 비웁니다(카테고리 켜짐은 그대로). */
        FUNCTION( TestCallable )
        void clear();

    private:
        mutable mutex                            _mutex;
        vector<DebugLine> _listLine              SW_GUARDED_BY( _mutex );
        vector<DebugSphere> _listSphere          SW_GUARDED_BY( _mutex );
        vector<Text> _listText                   SW_GUARDED_BY( _mutex );
        vector<ScreenMessage> _listScreenMessage SW_GUARDED_BY( _mutex );
        PROPERTY( NoSave )
        vector<DebugLine> _listVisibleLine;
        PROPERTY( NoSave )
        vector<DebugSphere>                          _listVisibleSphere;
        vector<Text>                                 _listVisibleText;
        vector<ScreenMessage>                        _listVisibleScreenMessage;
        unordered_set<hashed_string> _uniqueCategory SW_GUARDED_BY( _mutex ); ///< 본 카테고리(토글 UI 목록)
        const hashed_string                          _defaultCategory;        ///< `kDefaultCategoryName` 을 한 번 intern 한 이름이다(그리기 호출마다 intern 표를 찾지 않는다)
        const hashed_string                          _screenMessageCategory;  ///< `kScreenMessageCategoryName` 을 한 번 intern 한 이름이다
        size_t _carriedLineCount                     SW_GUARDED_BY( _mutex ); ///< 앞 `endFrame` 이 남긴 선 수 — 그 뒤 항목이 이번 프레임에 넣은 것이다(멈춘 프레임의 한 프레임짜리 교체)
        size_t _carriedSphereCount                   SW_GUARDED_BY( _mutex ); ///< 앞 `endFrame` 이 남긴 구 수
        size_t _carriedTextCount                     SW_GUARDED_BY( _mutex ); ///< 앞 `endFrame` 이 남긴 글자 수
        size_t _carriedScreenMessageCount            SW_GUARDED_BY( _mutex ); ///< 앞 `endFrame` 이 남긴 화면 고정 메시지 수
        /// @brief 끈 카테고리 — 씬 뷰 창 · `debugdraw.category` 가 끄는 도구 상태다. 처음 보는 카테고리는 켜져 있다.
        ToolState<unordered_set<hashed_string>> _uniqueDisabledCategory SW_GUARDED_BY( _mutex ){ *this, unordered_set<hashed_string>{}, &_mutex };
        /// @brief 장면에 가려지게 한 카테고리 — 끈 카테고리와 같은 도구 상태다.
        ToolState<unordered_set<hashed_string>> _uniqueOccludedCategory SW_GUARDED_BY( _mutex ){ *this, unordered_set<hashed_string>{}, &_mutex };
        EngineDebugDrawQueue                                            _engineDebugDrawQueue{ *this };

        SW_SUBSYSTEM_SLOT( DebugDrawQueueSubsystem, Required, GameVisible );
    };
} // namespace sw
