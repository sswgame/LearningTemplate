/**
 * @file CoreFwd.h
 * @brief 헤더가 포인터 · 참조 · 선언에만 쓰는 Core 값 형식(`AbsolutePath` · `Duration`)의 앞 선언입니다(언리얼 `CoreFwd.h` 자리).
 * @details 쓰는 헤더마다 `class X;` 를 손으로 적으면 정의의 class · struct 나 형식 꼴이 바뀔 때 그 줄을 모두 고쳐야 해 여기 한 곳에 둔다.
 *          Core 형식만 둔다. Engine 형식은 `Engine/Base/EngineFwd.h` 에 있다(아래 층이 위 층 이름을 알지 않게).
 */
#pragma once

namespace sw
{
    class AbsolutePath;
    class Duration;
} // namespace sw
