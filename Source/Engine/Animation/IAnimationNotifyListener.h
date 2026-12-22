/**
 * @file IAnimationNotifyListener.h
 * @brief 애니메이터(3D 스켈레탈, 2D 스프라이트)가 한 프레임에 울린 알림을 받는 쪽의 인터페이스(`IAnimationNotifyListener`, 알림 디스패치가 구현)와,
 *        루트 모션을 오브젝트에 옮기기 전에 고치는 쪽의 인터페이스(`IRootMotionModifier`, 모션 워핑이 구현)입니다.
 * @details 애니메이터는 받는 쪽이 무엇을 하는지(소리, 스폰, 판정) 모른다. 같은 오브젝트의 받는 쪽 하나를 등록하고(`setNotifyListener`), 알림을 모은 뒤 한 번
 *          넘긴다. 3D 는 애니메이션 시스템의 게임 스레드 마무리(`finishAnimationFrame`, 루트 모션 적용 전)에서, 2D 는 스프라이트 애니메이터의 틱
 *          (병렬 워커, `_bFromTick`)에서 호출한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/span.h"
#include "Core/Container/vector.h"
#include "Core/Math/Math.h"

#include "Engine/Animation/Core/IAnimationPlayable.h"

namespace sw
{
    /**
     * @struct AnimationNotifyFrame
     * @brief 한 프레임의 알림 묶음입니다. 가리키는 배열은 이 호출 동안만 유효합니다.
     * @details `_listActivePlayable` 은 현재 재생 중인(섞이는 슬롯과 레이어 포함) 재생할 것이다. 열린 구간 알림의 클립이 여기 없으면 그 구간은 끊긴 것이라
     *          받는 쪽이 `End` 를 대신 낸다(상태가 바뀌어 클립이 빠졌다).
     */
    struct AnimationNotifyFrame
    {
        vector_reference<const AnimationFiredNotify>      _listFired;
        vector_reference<const IAnimationPlayable* const> _listActivePlayable;
        float32                                           _deltaSeconds{ 0.0f };
        uint8                                             _bFromTick{ SW_FALSE };  ///< 병렬 틱 워커에서 호출됐다. 월드를 바꾸는 일은 틱 뒤로 미룬다.
        uint8                                             _bRestarted{ SW_FALSE }; ///< 재생할 것이 바뀌었다(같은 객체를 다른 구간으로 다시 쓰는 스프라이트). 받는 쪽은 열린 구간을 먼저 닫는다.
    };
} // namespace sw

namespace sw
{
    /** @brief 알림을 받는 쪽입니다. 애니메이터가 `setNotifyListener` 로 참조만 하므로, 받는 쪽이 사라지기 전에 등록을 해제해야 합니다. */
    class IAnimationNotifyListener
    {
    public:
        IAnimationNotifyListener()                                             = default;
        virtual ~IAnimationNotifyListener()                                    = default;
        IAnimationNotifyListener( const IAnimationNotifyListener& )            = delete;
        IAnimationNotifyListener& operator=( const IAnimationNotifyListener& ) = delete;

        /** @brief 이번 프레임의 알림이 울렸습니다(울린 것이 없어도 열린 구간의 틱을 위해 매 프레임 불립니다). */
        virtual void onAnimationNotifiesFired( const AnimationNotifyFrame& frame ) = 0;
        /**
         * @brief 받는 쪽이 이 이름의 알림을 처리할 수 있으면(표에 항목이 있으면) true 입니다.
         * @details 애니메이터 밖의 타임라인(페어드 애니메이션, 캐릭터)이 시작 전에 묻는다. 그쪽은 받는 쪽(알림 디스패치, 위 단)의 형식을 모르고 이 창구만 본다.
         */
        virtual bool hasNotify( const hashed_string& notify ) const = 0;
        /**
         * @brief 애니메이터 밖의 타임라인이 낸 순간 알림 하나를 처리합니다(게임 스레드). 구간 알림은 받지 않습니다.
         * @return 처리기를 불렀으면 true, 그 이름의 항목이 없으면 false 입니다.
         */
        virtual bool processExternalNotify( const AnimationFiredNotify& fired ) = 0;
    };

    /**
     * @class AnimationNotifyDispatch
     * @brief 애니메이터(스켈레탈 · 스프라이트)가 드는 받는 쪽 칸과 한 프레임에 울린 알림 목록입니다. 모으고 넘기는 때(게임 스레드 마무리 · 틱 워커)는 애니메이터가 정한다.
     */
    class AnimationNotifyDispatch
    {
    public:
        /** @brief 받는 쪽을 등록합니다(소유하지 않으며, nullptr 이면 해제합니다). */
        void                      setListener( IAnimationNotifyListener* pListener ) { _pListener = pListener; }
        IAnimationNotifyListener* getListener() const { return _pListener; }
        /** @brief 목록을 비우고 이번 프레임에 울린 알림을 받을 목록을 돌려줍니다(재생기 `update` 에 넘긴다). */
        vector<AnimationFiredNotify>* beginFrame()
        {
            _listFired.clear();
            return &_listFired;
        }
        /** @brief 이번 프레임에 모은 알림입니다(다음 `beginFrame` 까지 유효). */
        const vector<AnimationFiredNotify>& getFired() const { return _listFired; }
        /** @brief 받는 쪽이 있으면 모은 알림과 재생 중인 @p listActivePlayable 을 한 프레임으로 넘깁니다. 플래그 뜻은 `AnimationNotifyFrame` 과 같다. */
        void dispatch( vector_reference<const IAnimationPlayable* const> listActivePlayable, float32 deltaSeconds, bool bFromTick, bool bRestarted ) const
        {
            if ( _pListener == nullptr )
                return;
            AnimationNotifyFrame frame{};
            frame._listFired          = vector_reference<const AnimationFiredNotify>{ _listFired.data(), _listFired.size() };
            frame._listActivePlayable = listActivePlayable;
            frame._deltaSeconds       = deltaSeconds;
            frame._bFromTick          = bFromTick ? SW_TRUE : SW_FALSE;
            frame._bRestarted         = bRestarted ? SW_TRUE : SW_FALSE;
            _pListener->onAnimationNotifiesFired( frame );
        }

    private:
        vector<AnimationFiredNotify> _listFired{};
        IAnimationNotifyListener*    _pListener{ nullptr };
    };
} // namespace sw

namespace sw
{
    class AnimationClip;
    class SkeletalAnimatorComponent;

    /**
     * @struct RootMotionFrame
     * @brief 한 프레임의 루트 모션입니다. 오브젝트에 옮기기 직전의 값이며, 고치는 쪽이 이 값을 바꿉니다.
     * @details 이동은 월드 공간(오브젝트의 현재 회전과 배율로 돌린 것)이고, 회전은 오브젝트 로컬 회전 뒤에 곱할 차이(`로컬 × 차이`)다.
     *          `_previousClipTime` 에서 `_clipTime` 까지는 현재 슬롯 클립이 이번 프레임에 지나간 시각이다(반복으로 감겼으면 `_bClipWrapped`).
     */
    struct RootMotionFrame
    {
        float3               _worldTranslation{};
        quaternion           _rotation{};
        const AnimationClip* _pClip{ nullptr }; ///< 현재 슬롯이 바로 재생하는 클립이다. 블렌드 스페이스 · 포즈 노드면 nullptr(시각 축이 클립 시각이 아니다)
        float32              _previousClipTime{ 0.0f };
        float32              _clipTime{ 0.0f };
        float32              _deltaSeconds{ 0.0f };
        uint8                _bClipWrapped{ SW_FALSE };
    };
} // namespace sw

namespace sw
{
    /** @brief 루트 모션을 오브젝트에 옮기기 전에 고치는 쪽입니다(모션 워핑). 게임 스레드에서 불립니다. 애니메이터가 빌립니다. */
    class IRootMotionModifier
    {
    public:
        IRootMotionModifier()                                        = default;
        virtual ~IRootMotionModifier()                               = default;
        IRootMotionModifier( const IRootMotionModifier& )            = delete;
        IRootMotionModifier& operator=( const IRootMotionModifier& ) = delete;

        /** @brief 이번 프레임의 루트 모션을 고칩니다. @p animator 는 그 애니메이터이고, @p inoutFrame 의 이동과 회전을 바꿉니다. */
        virtual void modifyRootMotion( const SkeletalAnimatorComponent& animator, RootMotionFrame& inoutFrame ) = 0;
    };
} // namespace sw
