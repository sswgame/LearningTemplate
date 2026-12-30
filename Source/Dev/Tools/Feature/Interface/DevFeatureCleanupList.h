/**
 * @file DevFeatureCleanupList.h
 * @brief 개발 기능 하나가 붙인 것(구독 · 되돌릴 일)을 모아 쥐고, 기능이 떨어질 때 건 역순으로 푸는 해제 토큰 묶음입니다.
 * @details 붙이기 함수(`DevFeatureEntry`)는 이 묶음만 받는다. 떼기 함수가 따로 없어, 기능 DLL 이 떼기를 빠뜨려 명령 · 관찰자 · 데코레이터가 내려간 DLL 을
 *          가리키는 모양을 쓸 수 없다(게임 기능의 `ScopedGameFeature` 와 같은 틀, 언리얼 Game Features 액션의 Activating · Deactivating 짝을 범위 하나로 접은 것).
 *          `ScopedGameFeature` 를 쓰지 않는 이유: 그 범위는 게임 범위 서비스 · 카탈로그 · 전역 변수를 거는 Game 층 형식이라 Engine 높이의 DevTools 가 보지 못한다.
 */
#pragma once
#include "Core/Base/Macros.h"
#include "Core/Base/TypeAliases.h"
#include "Core/Container/vector.h"
#include "Core/Delegate/Delegate.h"
#include "Core/Delegate/Subscription.h"

namespace sw
{
    /**
     * @class DevFeatureCleanupList
     * @brief 개발 기능 하나의 해제 토큰 묶음입니다. 지우거나 `release` 하면 쥔 것을 건 역순으로 풉니다.
     * @details 주인은 등록부(`DevFeatureRegistrySubsystem`)다. 풀기는 기능 DLL 이 아직 올라 있을 때 한다(옛 이미지를 떼기 전, 새 이미지가 붙기 전).
     */
    class SW_DEV_TOOLS_API DevFeatureCleanupList final
    {
    public:
        DevFeatureCleanupList() = default;
        ~DevFeatureCleanupList() { release(); }
        DevFeatureCleanupList( const DevFeatureCleanupList& )            = delete;
        DevFeatureCleanupList& operator=( const DevFeatureCleanupList& ) = delete;

        /** @brief 구독 @p subscription 을 쥡니다(관찰자 · 데코레이터 · 처리기 등록). 빈 구독은 쥐지 않는다. */
        void addCleanup( Subscription subscription );
        /** @brief 풀 때 부를 일 @p cleanup 을 더합니다(구독으로 돌려받지 못하는 등록의 되돌리기). */
        void addCleanup( Delegate<void()> cleanup );
        /** @brief 쥔 것을 건 역순으로 모두 풉니다. 두 번 불러도 된다. */
        void release();
        /** @brief 쥔 토큰 수입니다(구독 + 되돌릴 일). */
        size_t getCleanupCount() const { return _listHeld.size(); }

    private:
        /** @brief 쥔 것 하나입니다. 둘 중 하나만 찬다. */
        struct CleanupEntry
        {
            Subscription     _subscription;
            Delegate<void()> _cleanup;
        };
        vector<CleanupEntry> _listHeld{}; ///< 건 차례
    };
} // namespace sw
