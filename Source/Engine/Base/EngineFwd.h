/**
 * @file EngineFwd.h
 * @brief 헤더가 포인터 · 참조 · 선언에만 쓰는 Engine 값 형식(`AssetID`)의 앞 선언입니다. Core 형식은 `Core/CoreFwd.h` 에 있다.
 * @details 쓰는 헤더마다 `class X;` 를 손으로 적으면 정의의 class · struct 나 형식 꼴이 바뀔 때 그 줄을 모두 고쳐야 해 여기 한 곳에 둔다.
 */
#pragma once

namespace sw
{
    class AssetID;
} // namespace sw
