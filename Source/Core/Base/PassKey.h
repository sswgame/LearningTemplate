/**
 * @file PassKey.h
 * @brief 모든 패스키(passkey, 친구만 만드는 빈 열쇠 형식)의 바탕입니다.
 * @details 열쇠는 물려받기만 하면 복사 · 이동 · 대입이 막힌다. 받은 쪽은 `const Key&` 로만 받고 멤버 · 람다 캡처에 들고 나가지 못하며, 만드는 쪽은 임시(`Key{}`)로만 넘긴다.
 *          새 열쇠가 복사를 다시 열지 못하게 하려고 규칙을 이 형식 하나에 둔다. 빈 바탕이라 크기 · 실행 비용은 없다.
 *          언리얼 · 유니티 · Godot 에는 이 관용구의 공용 바탕이 없다(Chromium `base::PassKey` 는 복사를 연다).
 * @note 파생 열쇠는 생성자를 private 로, 본문과 함께 `Key() {}` 로 적는다. `= default` 면 C++17 집합체가 될 수 있어 `{}` 가 private 를 비켜 간다.
 */
#pragma once

namespace sw
{
    /** @class PassKey @brief 파일 머리말 참고. 파생 열쇠만 만든다. */
    class PassKey
    {
    public:
        PassKey( const PassKey& )            = delete;
        PassKey& operator=( const PassKey& ) = delete;

    protected:
        constexpr PassKey() noexcept = default;
        ~PassKey()                   = default;
    };

    /**
     * @class KeyIssuer
     * @brief 위 층이 아래 층 열쇠 @p TKey 를 내는 바탕입니다. 열쇠는 `friend class KeyIssuer<자기>;` 한 줄로 받고, 위 층의 접근 형식이 이것을 private 로 물려받아
     *        자기 친구 목록에만 열쇠를 낸다(`EngineThreadAccess` 꼴). 그래서 아래 층 헤더는 위 층 형식 이름을 적지 않는다.
     * @details 물려받는 줄이 허가를 적는 자리다. 테스트는 테스트 파일 안에서 물려받는다. 언리얼 · 유니티 · Godot 은 층 사이 접근을 모듈 공개 API 로만 가르고 이 자리가 없다.
     */
    template <typename TKey>
    class KeyIssuer
    {
    protected:
        [[nodiscard]] static TKey issueKey() { return TKey{}; }
    };

    /**
     * @class WorkerReadFence
     * @brief "지금 이 주인의 데이터를 읽는 워커가 없다" 는 증표입니다. 워커 읽기와 겹쳐 고치는 길을 형식으로 막는다.
     * @details 워커가 읽는 데이터(내비메시 타일 · 격자 · 물리 씬)를 바꾸는 함수가 이 증표를 인자로 받으면, 워커를 기다리지(수확 · 읽기 구간 닫기) 않고 바꾸는 코드는
     *          컴파일되지 않는다. 증표는 주인 형식(`TOwner`)만 만든다. 주인마다 다른 형식이라 격자 줄의 증표로 내비메시를 바꾸지 못한다.
     *          경로 줄(`PathRequestQueue::Fence` — `complete` · `clear`)과 물리 읽기 구간(`ScenePhysicsSubsystem::closeReadScope`)이 같은 형식을 쓴다.
     *          유니티 잡 시스템의 안전 핸들(`AtomicSafetyHandle`)이 읽기 · 쓰기 겹침을 한 장치로 잡는 자리를 컴파일 시간 형식으로 둔다.
     *          증표는 받은 그 순간에만 참이다. 그래서 복사를 바탕(`PassKey`)이 막아 멤버에 두었다가 워커가 다시 돈 뒤에 쓰지 못하게 한다. 함수는 `const WorkerReadFence&` 로 받는다.
     */
    template <typename TOwner>
    class WorkerReadFence : public PassKey
    {
        friend TOwner;

    private:
        WorkerReadFence() {} // NOLINT(modernize-use-equals-default): 사용자 제공 생성자라야 C++17 집합체가 아니다 — 집합체면 아무나 `{}` 로 만든다
    };
} // namespace sw
