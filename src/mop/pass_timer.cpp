#include "pass_timer.h"

#include <algorithm>
#include <iterator>

namespace mop
{
namespace
{
constexpr float kMillisecondsPerSecond = 1000.0f;

void SafeRelease(ID3D11Query*& query)
{
    if (query)
    {
        query->Release();
        query = nullptr;
    }
}
}

void PassTimer::ReleaseQueries()
{
    SafeRelease(m_disjoint);
    SafeRelease(m_begin);
    SafeRelease(m_end);
    for (ID3D11Query*& mark : m_marks)
    {
        SafeRelease(mark);
    }
}

bool PassTimer::EnsureQueries(ID3D11DeviceContext* context)
{
    if (m_end)
    {
        return true;
    }
    if (m_failed)
    {
        return false;
    }
    ID3D11Device* device = nullptr;
    context->GetDevice(&device);
    D3D11_QUERY_DESC disjoint = {D3D11_QUERY_TIMESTAMP_DISJOINT, 0};
    D3D11_QUERY_DESC stamp = {D3D11_QUERY_TIMESTAMP, 0};
    m_failed = FAILED(device->CreateQuery(&disjoint, &m_disjoint)) || FAILED(device->CreateQuery(&stamp, &m_begin)) ||
               FAILED(device->CreateQuery(&stamp, &m_end));
    device->Release();
    if (m_failed)
    {
        ReleaseQueries();
    }
    return !m_failed;
}

void PassTimer::Collect(ID3D11DeviceContext* context)
{
    D3D11_QUERY_DATA_TIMESTAMP_DISJOINT clock = {};
    UINT64 begin = 0;
    UINT64 end = 0;
    if (context->GetData(m_disjoint, &clock, sizeof(clock), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK ||
        context->GetData(m_begin, &begin, sizeof(begin), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK ||
        context->GetData(m_end, &end, sizeof(end), D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK)
    {
        return;
    }
    UINT64 marks[kMostTimedParts] = {};
    for (int part = 0; part < kMostTimedParts; ++part)
    {
        if (m_marked[part] && context->GetData(m_marks[part], &marks[part], sizeof(marks[part]),
                                               D3D11_ASYNC_GETDATA_DONOTFLUSH) != S_OK)
        {
            return;
        }
    }
    m_state = State::Idle;
    if (!clock.Disjoint && clock.Frequency > 0 && end >= begin)
    {
        const float perTick = kMillisecondsPerSecond / static_cast<float>(clock.Frequency);
        UINT64 before = begin;
        for (int part = 0; part < kMostTimedParts; ++part)
        {
            if (m_marked[part] && marks[part] >= before)
            {
                m_parts[part] += static_cast<float>(marks[part] - before) * perTick;
                before = marks[part];
            }
        }
        m_total += static_cast<float>(end - begin) * perTick;
        ++m_measured;
    }
}

void PassTimer::Begin(ID3D11DeviceContext* context)
{
    if (!EnsureQueries(context))
    {
        return;
    }
    if (m_state == State::Waiting)
    {
        Collect(context);
    }
    if (m_state == State::Idle)
    {
        context->Begin(m_disjoint);
        context->End(m_begin);
        std::fill(std::begin(m_marked), std::end(m_marked), false);
        m_state = State::Open;
    }
}

void PassTimer::Mark(ID3D11DeviceContext* context, int part)
{
    if (m_state != State::Open)
    {
        return;
    }
    if (!m_marks[part])
    {
        ID3D11Device* device = nullptr;
        context->GetDevice(&device);
        const D3D11_QUERY_DESC stamp = {D3D11_QUERY_TIMESTAMP, 0};
        device->CreateQuery(&stamp, &m_marks[part]);
        device->Release();
    }
    if (m_marks[part])
    {
        context->End(m_marks[part]);
        m_marked[part] = true;
    }
}

void PassTimer::End(ID3D11DeviceContext* context)
{
    if (m_state == State::Open)
    {
        context->End(m_end);
        context->End(m_disjoint);
        m_state = State::Waiting;
    }
}

PassCost PassTimer::TakeCost()
{
    PassCost cost;
    cost.frames = m_measured;
    const float share = m_measured > 0 ? 1.0f / static_cast<float>(m_measured) : 0.0f;
    cost.milliseconds = m_total * share;
    for (int part = 0; part < kMostTimedParts; ++part)
    {
        cost.parts[part] = m_parts[part] * share;
        m_parts[part] = 0.0f;
    }
    m_total = 0.0f;
    m_measured = 0;
    return cost;
}

float PassTimer::TakeMilliseconds(unsigned& frames)
{
    const PassCost cost = TakeCost();
    frames = cost.frames;
    return cost.milliseconds;
}

void PassTimer::Release()
{
    ReleaseQueries();
    m_state = State::Idle;
    m_failed = false;
}
}
