// SPDX-FileCopyrightText: 2026 Danius Kalvaitis
// SPDX-License-Identifier: GPL-3.0-or-later

#include "app/agent/talk.h"

#include "app/session/design_session.h"
#include "geometry/shape_lock.h"
#include "log/log.h"

#include <Standard_Failure.hxx>

#include <exception>
#include <utility>

namespace kalve137::app::agent {

namespace {

constexpr std::size_t kLoggedName = 80;

Refusal failure(const std::string& reason)
{
    return {kFailed, reason.empty() ? "Kalve couldn't do it" : reason,
            "Ask for something smaller, such as one body or face. If that fails too, tell the user"};
}

void refuseOtherRevision(const Json& params, std::uint64_t revision)
{
    const auto expected = params.find(kExpectedRevision);
    if (expected == params.end()) {
        return;
    }
    if (!expected->is_number_unsigned()) {
        throw badField(kExpectedRevision, "\"expected_revision\" takes a whole number from 0");
    }
    if (*expected != revision) {
        throw Refusal("changed",
                      "The design was changed, it is at revision " + std::to_string(revision) + " and not at " +
                          expected->dump(),
                      "Read the design again before you go on");
    }
}

} // namespace

std::string Talk::answer(std::string_view line)
{
    RequestId id;
    std::string asked;
    const auto refused = [&](const Refusal& refusal) {
        if (refusal.code() == kFailed) {
            K137_WARN(App, "Agent request {} failed: {}", asked, refusal.what());
        }
        return errorLine(id, refusal, m_design->revision);
    };
    try {
        const Json request = parseLine(line);
        const auto number = request.find("id");
        if (number == request.end() || !number->is_number_unsigned()) {
            throw badField("id", "\"id\" takes a whole number from 0");
        }
        id = number->get<std::uint64_t>();
        refuseUnknownFields(request, {"id", "method", "params"});
        const std::string& method = textField(request, "method");
        const auto params = request.find("params");
        if (params == request.end() || !params->is_object()) {
            throw badField("params", "\"params\" takes an object");
        }
        asked = method;
        return resultLine(*id, result(method, *params));
    } catch (const Refusal& refusal) {
        return refused(refusal);
    } catch (const Standard_Failure& error) {
        return refused(failure(error.what() != nullptr ? error.what() : ""));
    } catch (const std::exception& error) {
        return refused(failure(error.what()));
    }
}

Json Talk::result(const std::string& method, const Json& params)
{
    if (method == "hello") {
        return hello(params);
    }
    if (!m_greeted) {
        throw Refusal("hello_first", "The first request of a connection is hello");
    }
    const Method* known = methodNamed(method);
    if (known == nullptr) {
        throw Refusal("unknown_method", "There is no method \"" + method + "\"");
    }
    refuseUnknownFields(params, known->fields);
    refuseOtherRevision(params, m_design->revision);
    const geometry::ShapeChangeLock lock;
    Json found = known->read(*m_design, params);
    Json answer{{"revision", m_design->revision}};
    if (const QString busy = m_design->busyReason(); !busy.isEmpty()) {
        answer["busy_reason"] = busy.toStdString();
    }
    for (const auto& field : found.items()) {
        answer[field.key()] = std::move(field.value());
    }
    return answer;
}

Json Talk::hello(const Json& params)
{
    const auto protocol = params.find("protocol");
    if (protocol == params.end() || !protocol->is_number_integer()) {
        throw badField("protocol", "\"protocol\" takes a whole number");
    }
    if (*protocol != kProtocol) {
        throw Refusal("wrong_protocol",
                      "The program speaks protocol " + protocol->dump() + " and Kalve speaks " +
                          std::to_string(kProtocol),
                      "Update the older one of the two");
    }
    refuseUnknownFields(params, {"protocol", "client"});
    const std::string& client = textField(params, "client");
    if (!std::exchange(m_greeted, true)) {
        K137_INFO(App, "Agent connected: {}",
                  Json(client.substr(0, kLoggedName)).dump(-1, ' ', true, Json::error_handler_t::replace));
    }
    return {{"protocol", kProtocol},
            {"app", "Kalve 137 " KALVE137_VERSION},
            {"design", m_design->session->displayName().toStdString()},
            {"revision", m_design->revision},
            {"units", {{"length", "mm"}, {"angle", "deg"}}}};
}

} // namespace kalve137::app::agent
