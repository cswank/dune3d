#include "http_api.hpp"
#include "openapi_spec.hpp"
#include "httplib/httplib.h"
#include "nlohmann/json.hpp"
#include "dune3d_appwindow.hpp"
#include "editor/editor.hpp"
#include "core/core.hpp"
#include "document/document.hpp"
#include "document/entity/all_entities.hpp"
#include "document/constraint/all_constraints.hpp"
#include "document/group/all_groups.hpp"
#include "document/group/igroup_solid_model.hpp"
#include "document/solid_model/solid_model.hpp"
#include "util/step_exporter.hpp"
#include "util/fs_util.hpp"
#include <glibmm/main.h>
#include <mutex>
#include <condition_variable>
#include <iostream>

namespace dune3d {
using json = nlohmann::json;

// Run a function on the GTK main thread and wait for the result
template <typename Func> static json run_on_main(Func &&func)
{
    json result;
    std::mutex mtx;
    std::condition_variable cv;
    bool done = false;

    Glib::signal_idle().connect_once([&]() {
        try {
            result = func();
        }
        catch (const std::exception &e) {
            result = {{"error", e.what()}};
        }
        catch (...) {
            result = {{"error", "unknown error"}};
        }
        {
            std::lock_guard lock(mtx);
            done = true;
        }
        cv.notify_one();
    });

    std::unique_lock lock(mtx);
    cv.wait(lock, [&] { return done; });
    return result;
}

static json parse_body(const httplib::Request &req)
{
    if (req.body.empty())
        return json::object();
    return json::parse(req.body);
}

// Parse entity1/entity2 as either {"entity":"uuid","point":N} or plain "uuid" (point defaults to 0)
static EntityAndPoint parse_entity_and_point(const json &j)
{
    if (j.is_string()) {
        return EntityAndPoint{UUID(j.get<std::string>()), 0};
    }
    return j.get<EntityAndPoint>();
}

static std::string solve_result_to_string(SolveResult r)
{
    switch (r) {
    case SolveResult::OKAY:
        return "okay";
    case SolveResult::DIDNT_CONVERGE:
        return "didnt_converge";
    case SolveResult::REDUNDANT_OKAY:
        return "redundant_okay";
    case SolveResult::REDUNDANT_DIDNT_CONVERGE:
        return "redundant_didnt_converge";
    case SolveResult::TOO_MANY_UNKNOWNS:
        return "too_many_unknowns";
    }
    return "unknown";
}

static json entity_to_json(const Entity &en, const Document &doc)
{
    json j;
    j["uuid"] = (std::string)en.m_uuid;
    j["type"] = Entity::get_type_name(en.get_type());
    j["group"] = (std::string)en.m_group;
    j["construction"] = en.m_construction;
    if (en.has_name())
        j["name"] = en.m_name;

    // Add point positions
    json points = json::object();
    for (unsigned int pt = 0; pt <= 4; pt++) {
        if (en.is_valid_point(pt)) {
            auto pos = en.get_point(pt, doc);
            points[std::to_string(pt)] = {pos.x, pos.y, pos.z};
        }
    }
    j["points"] = points;

    // Type-specific fields
    if (auto *line2d = dynamic_cast<const EntityLine2D *>(&en)) {
        j["p1"] = {line2d->m_p1.x, line2d->m_p1.y};
        j["p2"] = {line2d->m_p2.x, line2d->m_p2.y};
        j["wrkpl"] = (std::string)line2d->m_wrkpl;
    }
    else if (auto *arc2d = dynamic_cast<const EntityArc2D *>(&en)) {
        j["from"] = {arc2d->m_from.x, arc2d->m_from.y};
        j["to"] = {arc2d->m_to.x, arc2d->m_to.y};
        j["center"] = {arc2d->m_center.x, arc2d->m_center.y};
        j["wrkpl"] = (std::string)arc2d->m_wrkpl;
    }
    else if (auto *circle2d = dynamic_cast<const EntityCircle2D *>(&en)) {
        j["center"] = {circle2d->m_center.x, circle2d->m_center.y};
        j["radius"] = circle2d->m_radius;
        j["wrkpl"] = (std::string)circle2d->m_wrkpl;
    }
    else if (auto *point2d = dynamic_cast<const EntityPoint2D *>(&en)) {
        j["p"] = {point2d->m_p.x, point2d->m_p.y};
        j["wrkpl"] = (std::string)point2d->m_wrkpl;
    }
    else if (auto *line3d = dynamic_cast<const EntityLine3D *>(&en)) {
        j["p1"] = {line3d->m_p1.x, line3d->m_p1.y, line3d->m_p1.z};
        j["p2"] = {line3d->m_p2.x, line3d->m_p2.y, line3d->m_p2.z};
    }
    else if (auto *bezier2d = dynamic_cast<const EntityBezier2D *>(&en)) {
        j["p1"] = {bezier2d->m_p1.x, bezier2d->m_p1.y};
        j["p2"] = {bezier2d->m_p2.x, bezier2d->m_p2.y};
        j["c1"] = {bezier2d->m_c1.x, bezier2d->m_c1.y};
        j["c2"] = {bezier2d->m_c2.x, bezier2d->m_c2.y};
        j["wrkpl"] = (std::string)bezier2d->m_wrkpl;
    }
    else if (auto *wrkpl = dynamic_cast<const EntityWorkplane *>(&en)) {
        j["origin"] = {wrkpl->m_origin.x, wrkpl->m_origin.y, wrkpl->m_origin.z};
        auto n = wrkpl->get_normal_vector();
        j["normal"] = {n.x, n.y, n.z};
        j["size"] = {wrkpl->m_size.x, wrkpl->m_size.y};
    }
    return j;
}

static json constraint_to_json(const Constraint &co)
{
    json j;
    j["uuid"] = (std::string)co.m_uuid;
    j["type"] = co.get_type_name();
    j["group"] = (std::string)co.m_group;
    // Include the full serialized form for completeness
    j["data"] = co.serialize();
    return j;
}

static json group_to_json(const Group &gr, const Document &doc)
{
    json j;
    j["uuid"] = (std::string)gr.m_uuid;
    j["type"] = gr.get_type_name();
    j["name"] = gr.m_name;
    j["index"] = gr.get_index();
    j["dof"] = gr.m_dof;
    j["solve_result"] = solve_result_to_string(gr.m_solve_result);
    j["active_wrkpl"] = (std::string)gr.m_active_wrkpl;
    if (gr.m_body)
        j["body"] = gr.m_body->m_name;
    else
        j["body"] = nullptr;

    auto msgs = gr.get_messages();
    json msg_arr = json::array();
    for (const auto &m : msgs) {
        msg_arr.push_back(m.message);
    }
    j["messages"] = msg_arr;

    // Type-specific data from serialization
    j["data"] = gr.serialize(doc);
    return j;
}

static glm::dvec2 vec2_from_json(const json &j)
{
    return {j.at(0).get<double>(), j.at(1).get<double>()};
}

static glm::dvec3 vec3_from_json(const json &j)
{
    return {j.at(0).get<double>(), j.at(1).get<double>(), j.at(2).get<double>()};
}

HttpApi::HttpApi(Dune3DAppWindow &win) : m_win(win)
{
    m_server = std::make_unique<httplib::Server>();
    setup_routes();
}

HttpApi::~HttpApi()
{
    stop();
}

void HttpApi::start(int port)
{
    m_thread = std::thread([this, port]() {
        std::cout << "HTTP API listening on port " << port << std::endl;
        m_server->listen("127.0.0.1", port);
    });
}

void HttpApi::stop()
{
    if (m_server)
        m_server->stop();
    if (m_thread.joinable())
        m_thread.join();
}

void HttpApi::setup_routes()
{
    // ==================== OPENAPI SPEC ====================
    m_server->Get("/api/openapi.json", [](const httplib::Request &, httplib::Response &res) {
        static auto spec = get_openapi_spec().dump();
        res.set_content(spec, "application/json");
    });

    // ==================== STATUS ====================
    m_server->Get("/api/status", [this](const httplib::Request &, httplib::Response &res) {
        auto result = run_on_main([this]() -> json {
            json j;
            j["status"] = "ok";
            j["app"] = "dune3d";
            auto &core = m_win.get_core();
            j["has_documents"] = core.has_documents();
            if (core.has_documents()) {
                j["current_group"] = (std::string)core.get_current_group();
            }
            return j;
        });
        res.set_content(result.dump(), "application/json");
    });

    // ==================== DOCUMENT MANAGEMENT ====================
    m_server->Post("/api/new-document", [this](const httplib::Request &, httplib::Response &res) {
        auto result = run_on_main([this]() -> json {
            auto doc_uu = m_win.new_document();
            auto &core = m_win.get_core();
            auto &doc = core.get_current_document();

            // Find reference group and its workplanes
            auto &ref_group = doc.get_reference_group();
            json j;
            j["document"] = (std::string)doc_uu;
            j["reference_group"] = (std::string)ref_group.m_uuid;
            j["workplane_xy"] = (std::string)ref_group.get_workplane_xy_uuid();
            j["workplane_yz"] = (std::string)ref_group.get_workplane_yz_uuid();
            j["workplane_zx"] = (std::string)ref_group.get_workplane_zx_uuid();
            return j;
        });
        res.set_content(result.dump(), "application/json");
    });

    m_server->Post("/api/save", [this](const httplib::Request &req, httplib::Response &res) {
        auto result = run_on_main([this, &req]() -> json {
            auto body = parse_body(req);
            auto &core = m_win.get_core();
            if (body.contains("path")) {
                core.save_as(body.at("path").get<std::string>());
            }
            else {
                core.save();
            }
            return {{"status", "ok"}};
        });
        res.set_content(result.dump(), "application/json");
    });

    m_server->Get("/api/document", [this](const httplib::Request &, httplib::Response &res) {
        auto result = run_on_main([this]() -> json {
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc = core.get_current_document();
            json j;
            j["current_group"] = (std::string)core.get_current_group();

            // Groups
            json groups = json::array();
            for (auto *gr : doc.get_groups_sorted()) {
                groups.push_back(group_to_json(*gr, doc));
            }
            j["groups"] = groups;

            // Entities
            json entities = json::array();
            for (auto &[uu, en] : doc.m_entities) {
                entities.push_back(entity_to_json(*en, doc));
            }
            j["entities"] = entities;

            // Constraints
            json constraints = json::array();
            for (auto &[uu, co] : doc.m_constraints) {
                constraints.push_back(constraint_to_json(*co));
            }
            j["constraints"] = constraints;
            return j;
        });
        res.set_content(result.dump(), "application/json");
    });

    // ==================== GROUPS ====================
    m_server->Get("/api/groups", [this](const httplib::Request &, httplib::Response &res) {
        auto result = run_on_main([this]() -> json {
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc = core.get_current_document();
            json groups = json::array();
            for (auto *gr : doc.get_groups_sorted()) {
                groups.push_back(group_to_json(*gr, doc));
            }
            return groups;
        });
        res.set_content(result.dump(), "application/json");
    });

    m_server->Post("/api/groups/sketch", [this](const httplib::Request &req, httplib::Response &res) {
        auto result = run_on_main([this, &req]() -> json {
            auto body = parse_body(req);
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc = core.get_current_document();
            auto &current_group = doc.get_group(core.get_current_group());

            auto &group = doc.insert_group<GroupSketch>(UUID::random(), current_group.m_uuid);
            group.m_name = doc.find_next_group_name(Group::Type::SKETCH);
            if (body.contains("name"))
                group.m_name = body.at("name").get<std::string>();
            if (body.contains("active_wrkpl"))
                group.m_active_wrkpl = UUID(body.at("active_wrkpl").get<std::string>());

            doc.set_group_generate_pending(group.m_uuid);
            core.set_needs_save();
            core.rebuild("api: create sketch");
            m_win.canvas_update();

            return group_to_json(group, doc);
        });
        res.set_content(result.dump(), "application/json");
    });

    m_server->Post("/api/groups/extrude", [this](const httplib::Request &req, httplib::Response &res) {
        auto result = run_on_main([this, &req]() -> json {
            auto body = parse_body(req);
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc = core.get_current_document();
            auto &current_group = doc.get_group(core.get_current_group());

            auto &group = doc.insert_group<GroupExtrude>(UUID::random(), current_group.m_uuid);
            group.m_name = doc.find_next_group_name(Group::Type::EXTRUDE);
            if (body.contains("name"))
                group.m_name = body.at("name").get<std::string>();

            if (body.contains("source_group"))
                group.m_source_group = UUID(body.at("source_group").get<std::string>());
            else
                group.m_source_group = current_group.m_uuid;

            if (body.contains("wrkpl"))
                group.m_wrkpl = UUID(body.at("wrkpl").get<std::string>());
            else if (current_group.m_active_wrkpl)
                group.m_wrkpl = current_group.m_active_wrkpl;

            if (body.contains("dvec"))
                group.m_dvec = vec3_from_json(body.at("dvec"));
            else if (group.m_wrkpl)
                group.m_dvec = doc.get_entity<EntityWorkplane>(group.m_wrkpl).get_normal_vector();

            if (body.contains("mode")) {
                auto mode = body.at("mode").get<std::string>();
                if (mode == "single")
                    group.m_mode = GroupExtrude::Mode::SINGLE;
                else if (mode == "offset")
                    group.m_mode = GroupExtrude::Mode::OFFSET;
                else if (mode == "offset_symmetric")
                    group.m_mode = GroupExtrude::Mode::OFFSET_SYMMETRIC;
            }

            if (body.contains("operation")) {
                auto op = body.at("operation").get<std::string>();
                if (op == "union")
                    group.m_operation = IGroupSolidModel::Operation::UNION;
                else if (op == "difference")
                    group.m_operation = IGroupSolidModel::Operation::DIFFERENCE;
                else if (op == "intersection")
                    group.m_operation = IGroupSolidModel::Operation::INTERSECTION;
            }

            doc.set_group_generate_pending(group.m_uuid);
            core.set_needs_save();
            try {
                core.rebuild("api: create extrude");
            }
            catch (const std::exception &e) {
                std::cerr << "HTTP API: extrude rebuild exception: " << e.what() << std::endl;
                return json{{"error", std::string("rebuild failed: ") + e.what()}};
            }
            m_win.canvas_update();

            return group_to_json(group, doc);
        });
        res.set_content(result.dump(), "application/json");
    });

    m_server->Post("/api/groups/fillet", [this](const httplib::Request &req, httplib::Response &res) {
        auto result = run_on_main([this, &req]() -> json {
            auto body = parse_body(req);
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc = core.get_current_document();
            auto &current_group = doc.get_group(core.get_current_group());

            auto &group = doc.insert_group<GroupFillet>(UUID::random(), current_group.m_uuid);
            group.m_name = doc.find_next_group_name(Group::Type::FILLET);
            if (body.contains("name"))
                group.m_name = body.at("name").get<std::string>();
            if (body.contains("radius"))
                group.m_radius = body.at("radius").get<double>();
            if (body.contains("edges")) {
                for (auto &e : body.at("edges"))
                    group.m_edges.insert(e.get<unsigned int>());
            }

            doc.set_group_generate_pending(group.m_uuid);
            core.set_needs_save();
            core.rebuild("api: create fillet");
            m_win.canvas_update();

            return group_to_json(group, doc);
        });
        res.set_content(result.dump(), "application/json");
    });

    m_server->Post("/api/groups/chamfer", [this](const httplib::Request &req, httplib::Response &res) {
        auto result = run_on_main([this, &req]() -> json {
            auto body = parse_body(req);
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc = core.get_current_document();
            auto &current_group = doc.get_group(core.get_current_group());

            auto &group = doc.insert_group<GroupChamfer>(UUID::random(), current_group.m_uuid);
            group.m_name = doc.find_next_group_name(Group::Type::CHAMFER);
            if (body.contains("name"))
                group.m_name = body.at("name").get<std::string>();
            if (body.contains("radius"))
                group.m_radius = body.at("radius").get<double>();
            if (body.contains("radius2"))
                group.m_radius2 = body.at("radius2").get<double>();
            if (body.contains("edges")) {
                for (auto &e : body.at("edges"))
                    group.m_edges.insert(e.get<unsigned int>());
            }

            doc.set_group_generate_pending(group.m_uuid);
            core.set_needs_save();
            core.rebuild("api: create chamfer");
            m_win.canvas_update();

            return group_to_json(group, doc);
        });
        res.set_content(result.dump(), "application/json");
    });

    m_server->Post("/api/groups/lathe", [this](const httplib::Request &req, httplib::Response &res) {
        auto result = run_on_main([this, &req]() -> json {
            auto body = parse_body(req);
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc = core.get_current_document();
            auto &current_group = doc.get_group(core.get_current_group());

            auto &group = doc.insert_group<GroupLathe>(UUID::random(), current_group.m_uuid);
            group.m_name = doc.find_next_group_name(Group::Type::LATHE);
            if (body.contains("name"))
                group.m_name = body.at("name").get<std::string>();

            if (body.contains("source_group"))
                group.m_source_group = UUID(body.at("source_group").get<std::string>());
            else
                group.m_source_group = current_group.m_uuid;

            if (body.contains("wrkpl"))
                group.m_wrkpl = UUID(body.at("wrkpl").get<std::string>());
            else if (current_group.m_active_wrkpl)
                group.m_wrkpl = current_group.m_active_wrkpl;

            if (body.contains("origin"))
                group.m_origin = body.at("origin").get<EntityAndPoint>();
            if (body.contains("normal"))
                group.m_normal = UUID(body.at("normal").get<std::string>());

            if (body.contains("operation")) {
                auto op = body.at("operation").get<std::string>();
                if (op == "union")
                    group.m_operation = IGroupSolidModel::Operation::UNION;
                else if (op == "difference")
                    group.m_operation = IGroupSolidModel::Operation::DIFFERENCE;
                else if (op == "intersection")
                    group.m_operation = IGroupSolidModel::Operation::INTERSECTION;
            }

            doc.set_group_generate_pending(group.m_uuid);
            core.set_needs_save();
            core.rebuild("api: create lathe");
            m_win.canvas_update();

            return group_to_json(group, doc);
        });
        res.set_content(result.dump(), "application/json");
    });

    m_server->Post("/api/groups/revolve", [this](const httplib::Request &req, httplib::Response &res) {
        auto result = run_on_main([this, &req]() -> json {
            auto body = parse_body(req);
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc = core.get_current_document();
            auto &current_group = doc.get_group(core.get_current_group());

            auto &group = doc.insert_group<GroupRevolve>(UUID::random(), current_group.m_uuid);
            group.m_name = doc.find_next_group_name(Group::Type::REVOLVE);
            if (body.contains("name"))
                group.m_name = body.at("name").get<std::string>();

            if (body.contains("source_group"))
                group.m_source_group = UUID(body.at("source_group").get<std::string>());
            else
                group.m_source_group = current_group.m_uuid;

            if (body.contains("wrkpl"))
                group.m_wrkpl = UUID(body.at("wrkpl").get<std::string>());
            else if (current_group.m_active_wrkpl)
                group.m_wrkpl = current_group.m_active_wrkpl;

            if (body.contains("origin"))
                group.m_origin = body.at("origin").get<EntityAndPoint>();
            if (body.contains("normal"))
                group.m_normal = UUID(body.at("normal").get<std::string>());
            if (body.contains("angle"))
                group.m_angle = body.at("angle").get<double>();

            if (body.contains("operation")) {
                auto op = body.at("operation").get<std::string>();
                if (op == "union")
                    group.m_operation = IGroupSolidModel::Operation::UNION;
                else if (op == "difference")
                    group.m_operation = IGroupSolidModel::Operation::DIFFERENCE;
                else if (op == "intersection")
                    group.m_operation = IGroupSolidModel::Operation::INTERSECTION;
            }

            doc.set_group_generate_pending(group.m_uuid);
            core.set_needs_save();
            core.rebuild("api: create revolve");
            m_win.canvas_update();

            return group_to_json(group, doc);
        });
        res.set_content(result.dump(), "application/json");
    });

    m_server->Post("/api/groups/linear-array", [this](const httplib::Request &req, httplib::Response &res) {
        auto result = run_on_main([this, &req]() -> json {
            auto body = parse_body(req);
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc = core.get_current_document();
            auto &current_group = doc.get_group(core.get_current_group());

            auto &group = doc.insert_group<GroupLinearArray>(UUID::random(), current_group.m_uuid);
            group.m_name = doc.find_next_group_name(Group::Type::LINEAR_ARRAY);
            if (body.contains("name"))
                group.m_name = body.at("name").get<std::string>();

            if (body.contains("source_group"))
                group.m_source_group = UUID(body.at("source_group").get<std::string>());
            else
                group.m_source_group = current_group.m_uuid;

            group.m_active_wrkpl = current_group.m_active_wrkpl;
            if (body.contains("count"))
                group.m_count = body.at("count").get<unsigned int>();
            if (body.contains("dvec"))
                group.m_dvec = vec3_from_json(body.at("dvec"));
            if (body.contains("offset_vec"))
                group.m_offset_vec = vec3_from_json(body.at("offset_vec"));

            if (body.contains("operation")) {
                auto op = body.at("operation").get<std::string>();
                if (op == "union")
                    group.m_operation = IGroupSolidModel::Operation::UNION;
                else if (op == "difference")
                    group.m_operation = IGroupSolidModel::Operation::DIFFERENCE;
                else if (op == "intersection")
                    group.m_operation = IGroupSolidModel::Operation::INTERSECTION;
            }

            doc.set_group_generate_pending(group.m_uuid);
            core.set_needs_save();
            core.rebuild("api: create linear array");
            m_win.canvas_update();

            return group_to_json(group, doc);
        });
        res.set_content(result.dump(), "application/json");
    });

    m_server->Post("/api/groups/polar-array", [this](const httplib::Request &req, httplib::Response &res) {
        auto result = run_on_main([this, &req]() -> json {
            auto body = parse_body(req);
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc = core.get_current_document();
            auto &current_group = doc.get_group(core.get_current_group());

            auto &group = doc.insert_group<GroupPolarArray>(UUID::random(), current_group.m_uuid);
            group.m_name = doc.find_next_group_name(Group::Type::POLAR_ARRAY);
            if (body.contains("name"))
                group.m_name = body.at("name").get<std::string>();

            if (body.contains("source_group"))
                group.m_source_group = UUID(body.at("source_group").get<std::string>());
            else
                group.m_source_group = current_group.m_uuid;

            if (current_group.m_active_wrkpl)
                group.m_active_wrkpl = current_group.m_active_wrkpl;
            if (body.contains("active_wrkpl"))
                group.m_active_wrkpl = UUID(body.at("active_wrkpl").get<std::string>());

            if (body.contains("count"))
                group.m_count = body.at("count").get<unsigned int>();
            if (body.contains("center"))
                group.m_center = vec2_from_json(body.at("center"));
            if (body.contains("delta_angle"))
                group.m_delta_angle = body.at("delta_angle").get<double>();
            if (body.contains("offset_angle"))
                group.m_offset_angle = body.at("offset_angle").get<double>();

            if (body.contains("operation")) {
                auto op = body.at("operation").get<std::string>();
                if (op == "union")
                    group.m_operation = IGroupSolidModel::Operation::UNION;
                else if (op == "difference")
                    group.m_operation = IGroupSolidModel::Operation::DIFFERENCE;
                else if (op == "intersection")
                    group.m_operation = IGroupSolidModel::Operation::INTERSECTION;
            }

            doc.set_group_generate_pending(group.m_uuid);
            core.set_needs_save();
            core.rebuild("api: create polar array");
            m_win.canvas_update();

            return group_to_json(group, doc);
        });
        res.set_content(result.dump(), "application/json");
    });

    m_server->Post("/api/set-current-group", [this](const httplib::Request &req, httplib::Response &res) {
        auto result = run_on_main([this, &req]() -> json {
            auto body = parse_body(req);
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            UUID group_uu(body.at("group").get<std::string>());
            core.set_current_group(group_uu);
            m_win.canvas_update();
            return {{"status", "ok"}, {"current_group", (std::string)group_uu}};
        });
        res.set_content(result.dump(), "application/json");
    });

    // ==================== ENTITIES ====================
    m_server->Get("/api/entities", [this](const httplib::Request &req, httplib::Response &res) {
        auto result = run_on_main([this, &req]() -> json {
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc = core.get_current_document();

            UUID group_filter;
            if (req.has_param("group"))
                group_filter = UUID(req.get_param_value("group"));

            json entities = json::array();
            for (auto &[uu, en] : doc.m_entities) {
                if (group_filter && en->m_group != group_filter)
                    continue;
                entities.push_back(entity_to_json(*en, doc));
            }
            return entities;
        });
        res.set_content(result.dump(), "application/json");
    });

    m_server->Get(R"(/api/entities/([0-9a-f-]+))", [this](const httplib::Request &req, httplib::Response &res) {
        auto result = run_on_main([this, &req]() -> json {
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc = core.get_current_document();
            UUID uu(req.matches[1]);
            auto it = doc.m_entities.find(uu);
            if (it == doc.m_entities.end())
                return json{{"error", "entity not found"}};
            return entity_to_json(*it->second, doc);
        });
        res.set_content(result.dump(), "application/json");
    });

    // Create Line2D
    m_server->Post("/api/entities/line2d", [this](const httplib::Request &req, httplib::Response &res) {
        auto result = run_on_main([this, &req]() -> json {
            auto body = parse_body(req);
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc = core.get_current_document();

            auto &en = doc.add_entity<EntityLine2D>(UUID::random());
            en.m_p1 = vec2_from_json(body.at("p1"));
            en.m_p2 = vec2_from_json(body.at("p2"));
            en.m_wrkpl = UUID(body.at("wrkpl").get<std::string>());
            en.m_group = UUID(body.at("group").get<std::string>());
            if (body.contains("construction"))
                en.m_construction = body.at("construction").get<bool>();

            m_win.canvas_update();
            return entity_to_json(en, doc);
        });
        res.set_content(result.dump(), "application/json");
    });

    // Create Arc2D
    m_server->Post("/api/entities/arc2d", [this](const httplib::Request &req, httplib::Response &res) {
        auto result = run_on_main([this, &req]() -> json {
            auto body = parse_body(req);
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc = core.get_current_document();

            auto &en = doc.add_entity<EntityArc2D>(UUID::random());
            en.m_from = vec2_from_json(body.at("from"));
            en.m_to = vec2_from_json(body.at("to"));
            en.m_center = vec2_from_json(body.at("center"));
            en.m_wrkpl = UUID(body.at("wrkpl").get<std::string>());
            en.m_group = UUID(body.at("group").get<std::string>());
            if (body.contains("construction"))
                en.m_construction = body.at("construction").get<bool>();

            m_win.canvas_update();
            return entity_to_json(en, doc);
        });
        res.set_content(result.dump(), "application/json");
    });

    // Create Circle2D
    m_server->Post("/api/entities/circle2d", [this](const httplib::Request &req, httplib::Response &res) {
        auto result = run_on_main([this, &req]() -> json {
            auto body = parse_body(req);
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc = core.get_current_document();

            auto &en = doc.add_entity<EntityCircle2D>(UUID::random());
            en.m_center = vec2_from_json(body.at("center"));
            en.m_radius = body.at("radius").get<double>();
            en.m_wrkpl = UUID(body.at("wrkpl").get<std::string>());
            en.m_group = UUID(body.at("group").get<std::string>());
            if (body.contains("construction"))
                en.m_construction = body.at("construction").get<bool>();

            m_win.canvas_update();
            return entity_to_json(en, doc);
        });
        res.set_content(result.dump(), "application/json");
    });

    // Create Point2D
    m_server->Post("/api/entities/point2d", [this](const httplib::Request &req, httplib::Response &res) {
        auto result = run_on_main([this, &req]() -> json {
            auto body = parse_body(req);
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc = core.get_current_document();

            auto &en = doc.add_entity<EntityPoint2D>(UUID::random());
            en.m_p = vec2_from_json(body.at("p"));
            en.m_wrkpl = UUID(body.at("wrkpl").get<std::string>());
            en.m_group = UUID(body.at("group").get<std::string>());

            m_win.canvas_update();
            return entity_to_json(en, doc);
        });
        res.set_content(result.dump(), "application/json");
    });

    // Create Line3D
    m_server->Post("/api/entities/line3d", [this](const httplib::Request &req, httplib::Response &res) {
        auto result = run_on_main([this, &req]() -> json {
            auto body = parse_body(req);
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc = core.get_current_document();

            auto &en = doc.add_entity<EntityLine3D>(UUID::random());
            en.m_p1 = vec3_from_json(body.at("p1"));
            en.m_p2 = vec3_from_json(body.at("p2"));
            en.m_group = UUID(body.at("group").get<std::string>());
            if (body.contains("construction"))
                en.m_construction = body.at("construction").get<bool>();

            m_win.canvas_update();
            return entity_to_json(en, doc);
        });
        res.set_content(result.dump(), "application/json");
    });

    // Create Bezier2D
    m_server->Post("/api/entities/bezier2d", [this](const httplib::Request &req, httplib::Response &res) {
        auto result = run_on_main([this, &req]() -> json {
            auto body = parse_body(req);
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc = core.get_current_document();

            auto &en = doc.add_entity<EntityBezier2D>(UUID::random());
            en.m_p1 = vec2_from_json(body.at("p1"));
            en.m_p2 = vec2_from_json(body.at("p2"));
            en.m_c1 = vec2_from_json(body.at("c1"));
            en.m_c2 = vec2_from_json(body.at("c2"));
            en.m_wrkpl = UUID(body.at("wrkpl").get<std::string>());
            en.m_group = UUID(body.at("group").get<std::string>());
            if (body.contains("construction"))
                en.m_construction = body.at("construction").get<bool>();

            m_win.canvas_update();
            return entity_to_json(en, doc);
        });
        res.set_content(result.dump(), "application/json");
    });

    // Delete entity
    m_server->Delete(R"(/api/entities/([0-9a-f-]+))", [this](const httplib::Request &req, httplib::Response &res) {
        auto result = run_on_main([this, &req]() -> json {
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc = core.get_current_document();
            UUID uu(req.matches[1]);
            if (!doc.m_entities.count(uu))
                return json{{"error", "entity not found"}};

            // Get the entity's group before deleting
            auto entity_group = doc.m_entities.at(uu)->m_group;

            ItemsToDelete items;
            items.entities = {uu};
            auto extra = doc.get_additional_items_to_delete(items);
            items.append(extra);
            doc.delete_items(items);

            doc.set_group_solve_pending(entity_group);
            doc.set_group_update_solid_model_pending(entity_group);
            doc.set_group_generate_pending(entity_group);
            core.rebuild("api: delete entity");
            m_win.canvas_update();
            return {{"status", "ok"}, {"deleted_entities", items.entities.size()},
                    {"deleted_constraints", items.constraints.size()}};
        });
        res.set_content(result.dump(), "application/json");
    });

    // ==================== CONSTRAINTS ====================
    m_server->Get("/api/constraints", [this](const httplib::Request &req, httplib::Response &res) {
        auto result = run_on_main([this, &req]() -> json {
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc = core.get_current_document();

            UUID group_filter;
            if (req.has_param("group"))
                group_filter = UUID(req.get_param_value("group"));

            json constraints = json::array();
            for (auto &[uu, co] : doc.m_constraints) {
                if (group_filter && co->m_group != group_filter)
                    continue;
                constraints.push_back(constraint_to_json(*co));
            }
            return constraints;
        });
        res.set_content(result.dump(), "application/json");
    });

    // Coincident
    m_server->Post("/api/constraints/coincident", [this](const httplib::Request &req, httplib::Response &res) {
        auto result = run_on_main([this, &req]() -> json {
            auto body = parse_body(req);
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc = core.get_current_document();

            auto &co = doc.add_constraint<ConstraintPointsCoincident>(UUID::random());
            co.m_group = UUID(body.at("group").get<std::string>());
            co.m_entity1 = parse_entity_and_point(body.at("entity1"));
            co.m_entity2 = parse_entity_and_point(body.at("entity2"));
            if (body.contains("wrkpl"))
                co.m_wrkpl = UUID(body.at("wrkpl").get<std::string>());

            m_win.canvas_update();
            return constraint_to_json(co);
        });
        res.set_content(result.dump(), "application/json");
    });

    // Distance
    m_server->Post("/api/constraints/distance", [this](const httplib::Request &req, httplib::Response &res) {
        auto result = run_on_main([this, &req]() -> json {
            auto body = parse_body(req);
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc = core.get_current_document();

            auto &co = doc.add_constraint<ConstraintPointDistance>(UUID::random());
            co.m_group = UUID(body.at("group").get<std::string>());
            co.m_entity1 = parse_entity_and_point(body.at("entity1"));
            co.m_entity2 = parse_entity_and_point(body.at("entity2"));
            co.m_distance = body.at("distance").get<double>();
            if (body.contains("wrkpl"))
                co.m_wrkpl = UUID(body.at("wrkpl").get<std::string>());
            if (body.contains("measurement"))
                co.m_measurement = body.at("measurement").get<bool>();

            m_win.canvas_update();
            return constraint_to_json(co);
        });
        res.set_content(result.dump(), "application/json");
    });

    // Horizontal distance
    m_server->Post("/api/constraints/h-distance", [this](const httplib::Request &req, httplib::Response &res) {
        auto result = run_on_main([this, &req]() -> json {
            auto body = parse_body(req);
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc = core.get_current_document();

            auto &co = doc.add_constraint<ConstraintPointDistanceHorizontal>(UUID::random());
            co.m_group = UUID(body.at("group").get<std::string>());
            co.m_entity1 = parse_entity_and_point(body.at("entity1"));
            if (body.contains("entity2"))
                co.m_entity2 = parse_entity_and_point(body.at("entity2"));
            else if (body.contains("wrkpl"))
                co.m_entity2 = {UUID(body.at("wrkpl").get<std::string>()), 1}; // workplane origin
            co.m_distance = body.at("distance").get<double>();
            if (body.contains("wrkpl"))
                co.m_wrkpl = UUID(body.at("wrkpl").get<std::string>());

            m_win.canvas_update();
            return constraint_to_json(co);
        });
        res.set_content(result.dump(), "application/json");
    });

    // Vertical distance
    m_server->Post("/api/constraints/v-distance", [this](const httplib::Request &req, httplib::Response &res) {
        auto result = run_on_main([this, &req]() -> json {
            auto body = parse_body(req);
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc = core.get_current_document();

            auto &co = doc.add_constraint<ConstraintPointDistanceVertical>(UUID::random());
            co.m_group = UUID(body.at("group").get<std::string>());
            co.m_entity1 = parse_entity_and_point(body.at("entity1"));
            if (body.contains("entity2"))
                co.m_entity2 = parse_entity_and_point(body.at("entity2"));
            else if (body.contains("wrkpl"))
                co.m_entity2 = {UUID(body.at("wrkpl").get<std::string>()), 1}; // workplane origin
            co.m_distance = body.at("distance").get<double>();
            if (body.contains("wrkpl"))
                co.m_wrkpl = UUID(body.at("wrkpl").get<std::string>());

            m_win.canvas_update();
            return constraint_to_json(co);
        });
        res.set_content(result.dump(), "application/json");
    });

    // Horizontal
    m_server->Post("/api/constraints/horizontal", [this](const httplib::Request &req, httplib::Response &res) {
        auto result = run_on_main([this, &req]() -> json {
            auto body = parse_body(req);
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc = core.get_current_document();

            auto &co = doc.add_constraint<ConstraintHorizontal>(UUID::random());
            co.m_group = UUID(body.at("group").get<std::string>());
            if (body.at("entity1").is_string() && !body.contains("entity2")) {
                // Line UUID shorthand: expand to the line's two endpoints
                UUID line_uu(body.at("entity1").get<std::string>());
                co.m_entity1 = {line_uu, 1};
                co.m_entity2 = {line_uu, 2};
            }
            else {
                co.m_entity1 = parse_entity_and_point(body.at("entity1"));
                if (body.contains("entity2"))
                    co.m_entity2 = parse_entity_and_point(body.at("entity2"));
            }
            co.m_wrkpl = UUID(body.at("wrkpl").get<std::string>());

            m_win.canvas_update();
            return constraint_to_json(co);
        });
        res.set_content(result.dump(), "application/json");
    });

    // Vertical
    m_server->Post("/api/constraints/vertical", [this](const httplib::Request &req, httplib::Response &res) {
        auto result = run_on_main([this, &req]() -> json {
            auto body = parse_body(req);
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc = core.get_current_document();

            auto &co = doc.add_constraint<ConstraintVertical>(UUID::random());
            co.m_group = UUID(body.at("group").get<std::string>());
            if (body.at("entity1").is_string() && !body.contains("entity2")) {
                // Line UUID shorthand: expand to the line's two endpoints
                UUID line_uu(body.at("entity1").get<std::string>());
                co.m_entity1 = {line_uu, 1};
                co.m_entity2 = {line_uu, 2};
            }
            else {
                co.m_entity1 = parse_entity_and_point(body.at("entity1"));
                if (body.contains("entity2"))
                    co.m_entity2 = parse_entity_and_point(body.at("entity2"));
            }
            co.m_wrkpl = UUID(body.at("wrkpl").get<std::string>());

            m_win.canvas_update();
            return constraint_to_json(co);
        });
        res.set_content(result.dump(), "application/json");
    });

    // Parallel
    m_server->Post("/api/constraints/parallel", [this](const httplib::Request &req, httplib::Response &res) {
        auto result = run_on_main([this, &req]() -> json {
            auto body = parse_body(req);
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc = core.get_current_document();

            auto &co = doc.add_constraint<ConstraintParallel>(UUID::random());
            co.m_group = UUID(body.at("group").get<std::string>());
            co.m_entity1 = UUID(body.at("entity1").get<std::string>());
            co.m_entity2 = UUID(body.at("entity2").get<std::string>());
            co.m_wrkpl = UUID(body.at("wrkpl").get<std::string>());

            m_win.canvas_update();
            return constraint_to_json(co);
        });
        res.set_content(result.dump(), "application/json");
    });

    // Perpendicular
    m_server->Post("/api/constraints/perpendicular", [this](const httplib::Request &req, httplib::Response &res) {
        auto result = run_on_main([this, &req]() -> json {
            auto body = parse_body(req);
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc = core.get_current_document();

            auto &co = doc.add_constraint<ConstraintLinesPerpendicular>(UUID::random());
            co.m_group = UUID(body.at("group").get<std::string>());
            co.m_entity1 = UUID(body.at("entity1").get<std::string>());
            co.m_entity2 = UUID(body.at("entity2").get<std::string>());
            co.m_wrkpl = UUID(body.at("wrkpl").get<std::string>());

            m_win.canvas_update();
            return constraint_to_json(co);
        });
        res.set_content(result.dump(), "application/json");
    });

    // Equal length
    m_server->Post("/api/constraints/equal-length", [this](const httplib::Request &req, httplib::Response &res) {
        auto result = run_on_main([this, &req]() -> json {
            auto body = parse_body(req);
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc = core.get_current_document();

            auto &co = doc.add_constraint<ConstraintEqualLength>(UUID::random());
            co.m_group = UUID(body.at("group").get<std::string>());
            co.m_entity1 = UUID(body.at("entity1").get<std::string>());
            co.m_entity2 = UUID(body.at("entity2").get<std::string>());
            co.m_wrkpl = UUID(body.at("wrkpl").get<std::string>());

            m_win.canvas_update();
            return constraint_to_json(co);
        });
        res.set_content(result.dump(), "application/json");
    });

    // Equal radius
    m_server->Post("/api/constraints/equal-radius", [this](const httplib::Request &req, httplib::Response &res) {
        auto result = run_on_main([this, &req]() -> json {
            auto body = parse_body(req);
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc = core.get_current_document();

            auto &co = doc.add_constraint<ConstraintEqualRadius>(UUID::random());
            co.m_group = UUID(body.at("group").get<std::string>());
            co.m_entity1 = UUID(body.at("entity1").get<std::string>());
            co.m_entity2 = UUID(body.at("entity2").get<std::string>());

            m_win.canvas_update();
            return constraint_to_json(co);
        });
        res.set_content(result.dump(), "application/json");
    });

    // Diameter
    m_server->Post("/api/constraints/diameter", [this](const httplib::Request &req, httplib::Response &res) {
        auto result = run_on_main([this, &req]() -> json {
            auto body = parse_body(req);
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc = core.get_current_document();

            auto &co = doc.add_constraint<ConstraintDiameter>(UUID::random());
            co.m_group = UUID(body.at("group").get<std::string>());
            co.m_entity = UUID(body.at("entity").get<std::string>());
            co.m_distance = body.at("distance").get<double>();

            m_win.canvas_update();
            return constraint_to_json(co);
        });
        res.set_content(result.dump(), "application/json");
    });

    // Radius
    m_server->Post("/api/constraints/radius", [this](const httplib::Request &req, httplib::Response &res) {
        auto result = run_on_main([this, &req]() -> json {
            auto body = parse_body(req);
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc = core.get_current_document();

            auto &co = doc.add_constraint<ConstraintRadius>(UUID::random());
            co.m_group = UUID(body.at("group").get<std::string>());
            co.m_entity = UUID(body.at("entity").get<std::string>());
            co.m_distance = body.at("distance").get<double>();

            m_win.canvas_update();
            return constraint_to_json(co);
        });
        res.set_content(result.dump(), "application/json");
    });

    // Midpoint
    m_server->Post("/api/constraints/midpoint", [this](const httplib::Request &req, httplib::Response &res) {
        auto result = run_on_main([this, &req]() -> json {
            auto body = parse_body(req);
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc = core.get_current_document();

            auto &co = doc.add_constraint<ConstraintMidpoint>(UUID::random());
            co.m_group = UUID(body.at("group").get<std::string>());
            co.m_point = parse_entity_and_point(body.at("point"));
            co.m_line = UUID(body.at("line").get<std::string>());
            if (body.contains("wrkpl"))
                co.m_wrkpl = UUID(body.at("wrkpl").get<std::string>());

            m_win.canvas_update();
            return constraint_to_json(co);
        });
        res.set_content(result.dump(), "application/json");
    });

    // Angle
    m_server->Post("/api/constraints/angle", [this](const httplib::Request &req, httplib::Response &res) {
        auto result = run_on_main([this, &req]() -> json {
            auto body = parse_body(req);
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc = core.get_current_document();

            auto &co = doc.add_constraint<ConstraintLinesAngle>(UUID::random());
            co.m_group = UUID(body.at("group").get<std::string>());
            co.m_entity1 = UUID(body.at("entity1").get<std::string>());
            co.m_entity2 = UUID(body.at("entity2").get<std::string>());
            co.m_wrkpl = UUID(body.at("wrkpl").get<std::string>());
            co.m_angle = body.at("angle").get<double>();
            if (body.contains("negative"))
                co.m_negative = body.at("negative").get<bool>();

            m_win.canvas_update();
            return constraint_to_json(co);
        });
        res.set_content(result.dump(), "application/json");
    });

    // Point on line
    m_server->Post("/api/constraints/point-on-line", [this](const httplib::Request &req, httplib::Response &res) {
        auto result = run_on_main([this, &req]() -> json {
            auto body = parse_body(req);
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc = core.get_current_document();

            auto &co = doc.add_constraint<ConstraintPointOnLine>(UUID::random());
            co.m_group = UUID(body.at("group").get<std::string>());
            co.m_point = parse_entity_and_point(body.at("point"));
            co.m_line = UUID(body.at("line").get<std::string>());
            if (body.contains("wrkpl"))
                co.m_wrkpl = UUID(body.at("wrkpl").get<std::string>());

            m_win.canvas_update();
            return constraint_to_json(co);
        });
        res.set_content(result.dump(), "application/json");
    });

    // Point on circle
    m_server->Post("/api/constraints/point-on-circle", [this](const httplib::Request &req, httplib::Response &res) {
        auto result = run_on_main([this, &req]() -> json {
            auto body = parse_body(req);
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc = core.get_current_document();

            auto &co = doc.add_constraint<ConstraintPointOnCircle>(UUID::random());
            co.m_group = UUID(body.at("group").get<std::string>());
            co.m_point = parse_entity_and_point(body.at("point"));
            co.m_circle = UUID(body.at("circle").get<std::string>());

            m_win.canvas_update();
            return constraint_to_json(co);
        });
        res.set_content(result.dump(), "application/json");
    });

    // Tangent (arc-line)
    m_server->Post("/api/constraints/arc-line-tangent", [this](const httplib::Request &req, httplib::Response &res) {
        auto result = run_on_main([this, &req]() -> json {
            auto body = parse_body(req);
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc = core.get_current_document();

            auto &co = doc.add_constraint<ConstraintArcLineTangent>(UUID::random());
            co.m_group = UUID(body.at("group").get<std::string>());
            co.m_arc = body.at("arc").get<EntityAndPoint>();
            co.m_line = UUID(body.at("line").get<std::string>());

            m_win.canvas_update();
            return constraint_to_json(co);
        });
        res.set_content(result.dump(), "application/json");
    });

    // Tangent (arc-arc)
    m_server->Post("/api/constraints/arc-arc-tangent", [this](const httplib::Request &req, httplib::Response &res) {
        auto result = run_on_main([this, &req]() -> json {
            auto body = parse_body(req);
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc = core.get_current_document();

            auto &co = doc.add_constraint<ConstraintArcArcTangent>(UUID::random());
            co.m_group = UUID(body.at("group").get<std::string>());
            co.m_arc1 = body.at("arc1").get<EntityAndPoint>();
            co.m_arc2 = body.at("arc2").get<EntityAndPoint>();

            m_win.canvas_update();
            return constraint_to_json(co);
        });
        res.set_content(result.dump(), "application/json");
    });

    // Symmetric horizontal
    m_server->Post("/api/constraints/symmetric-h", [this](const httplib::Request &req, httplib::Response &res) {
        auto result = run_on_main([this, &req]() -> json {
            auto body = parse_body(req);
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc = core.get_current_document();

            auto &co = doc.add_constraint<ConstraintSymmetricHorizontal>(UUID::random());
            co.m_group = UUID(body.at("group").get<std::string>());
            co.m_entity1 = parse_entity_and_point(body.at("entity1"));
            co.m_entity2 = parse_entity_and_point(body.at("entity2"));
            co.m_wrkpl = UUID(body.at("wrkpl").get<std::string>());

            m_win.canvas_update();
            return constraint_to_json(co);
        });
        res.set_content(result.dump(), "application/json");
    });

    // Symmetric vertical
    m_server->Post("/api/constraints/symmetric-v", [this](const httplib::Request &req, httplib::Response &res) {
        auto result = run_on_main([this, &req]() -> json {
            auto body = parse_body(req);
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc = core.get_current_document();

            auto &co = doc.add_constraint<ConstraintSymmetricVertical>(UUID::random());
            co.m_group = UUID(body.at("group").get<std::string>());
            co.m_entity1 = parse_entity_and_point(body.at("entity1"));
            co.m_entity2 = parse_entity_and_point(body.at("entity2"));
            co.m_wrkpl = UUID(body.at("wrkpl").get<std::string>());

            m_win.canvas_update();
            return constraint_to_json(co);
        });
        res.set_content(result.dump(), "application/json");
    });

    // Symmetric line
    m_server->Post("/api/constraints/symmetric-line", [this](const httplib::Request &req, httplib::Response &res) {
        auto result = run_on_main([this, &req]() -> json {
            auto body = parse_body(req);
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc = core.get_current_document();

            auto &co = doc.add_constraint<ConstraintSymmetricLine>(UUID::random());
            co.m_group = UUID(body.at("group").get<std::string>());
            co.m_entity1 = parse_entity_and_point(body.at("entity1"));
            co.m_entity2 = parse_entity_and_point(body.at("entity2"));
            co.m_line = UUID(body.at("line").get<std::string>());
            co.m_wrkpl = UUID(body.at("wrkpl").get<std::string>());

            m_win.canvas_update();
            return constraint_to_json(co);
        });
        res.set_content(result.dump(), "application/json");
    });

    // Point-line distance
    m_server->Post("/api/constraints/point-line-distance", [this](const httplib::Request &req, httplib::Response &res) {
        auto result = run_on_main([this, &req]() -> json {
            auto body = parse_body(req);
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc = core.get_current_document();

            auto &co = doc.add_constraint<ConstraintPointLineDistance>(UUID::random());
            co.m_group = UUID(body.at("group").get<std::string>());
            co.m_point = parse_entity_and_point(body.at("point"));
            co.m_line = UUID(body.at("line").get<std::string>());
            co.m_distance = body.at("distance").get<double>();
            if (body.contains("wrkpl"))
                co.m_wrkpl = UUID(body.at("wrkpl").get<std::string>());

            m_win.canvas_update();
            return constraint_to_json(co);
        });
        res.set_content(result.dump(), "application/json");
    });

    // Delete constraint
    m_server->Delete(R"(/api/constraints/([0-9a-f-]+))", [this](const httplib::Request &req, httplib::Response &res) {
        auto result = run_on_main([this, &req]() -> json {
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc = core.get_current_document();
            UUID uu(req.matches[1]);
            if (!doc.m_constraints.count(uu))
                return json{{"error", "constraint not found"}};

            // Get the constraint's group before deleting
            auto constraint_group = doc.m_constraints.at(uu)->m_group;

            ItemsToDelete items;
            items.constraints = {uu};
            doc.delete_items(items);

            doc.set_group_solve_pending(constraint_group);
            doc.set_group_update_solid_model_pending(constraint_group);
            core.rebuild("api: delete constraint");
            m_win.canvas_update();
            return {{"status", "ok"}};
        });
        res.set_content(result.dump(), "application/json");
    });

    // ==================== SOLVE & REBUILD ====================
    m_server->Post("/api/solve", [this](const httplib::Request &, httplib::Response &res) {
        auto result = run_on_main([this]() -> json {
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc = core.get_current_document();

            // Set all groups pending from the first group
            auto groups = doc.get_groups_sorted();
            if (!groups.empty()) {
                doc.set_group_solve_pending(groups.front()->m_uuid);
                doc.set_group_update_solid_model_pending(groups.front()->m_uuid);
                doc.set_group_generate_pending(groups.front()->m_uuid);
            }

            core.rebuild("api: solve");
            m_win.canvas_update();

            // Return solve results for all groups
            json results = json::array();
            for (auto *gr : doc.get_groups_sorted()) {
                json gj;
                gj["uuid"] = (std::string)gr->m_uuid;
                gj["name"] = gr->m_name;
                gj["dof"] = gr->m_dof;
                gj["solve_result"] = solve_result_to_string(gr->m_solve_result);
                auto msgs = gr->get_messages();
                json msg_arr = json::array();
                for (const auto &m : msgs)
                    msg_arr.push_back(m.message);
                gj["messages"] = msg_arr;
                results.push_back(gj);
            }
            return {{"status", "ok"}, {"groups", results}};
        });
        res.set_content(result.dump(), "application/json");
    });

    // ==================== EXPORT ====================
    m_server->Post("/api/export/step", [this](const httplib::Request &req, httplib::Response &res) {
        auto result = run_on_main([this, &req]() -> json {
            auto body = parse_body(req);
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc_info = core.get_current_idocument_info();
            auto &doc = doc_info.get_document();
            auto path = body.at("path").get<std::string>();

            if (body.contains("group")) {
                UUID group_uu(body.at("group").get<std::string>());
                auto &group = doc.get_group(group_uu);
                if (auto gr = dynamic_cast<const IGroupSolidModel *>(&group)) {
                    auto model = gr->get_solid_model();
                    if (!model)
                        return json{{"error", "group has no solid model"}};
                    STEPExporter exporter(doc_info.get_stem().c_str());
                    const char *name = group.find_body(doc).body.m_name.c_str();
                    model->add_to_step_exporter(exporter, name);
                    exporter.write(path);
                }
                else {
                    return json{{"error", "group does not have a solid model"}};
                }
            }
            else {
                // Export all
                STEPExporter exporter(doc_info.get_stem().c_str());
                auto groups_by_body = doc.get_groups_by_body();
                for (auto body_groups : groups_by_body) {
                    const SolidModel *last_solid_model = nullptr;
                    for (auto group : body_groups.groups) {
                        if (auto gr = dynamic_cast<const IGroupSolidModel *>(group)) {
                            if (gr->get_solid_model())
                                last_solid_model = gr->get_solid_model();
                        }
                    }
                    if (last_solid_model)
                        last_solid_model->add_to_step_exporter(exporter, body_groups.body.m_name.c_str());
                }
                exporter.write(path);
            }
            return {{"status", "ok"}, {"path", path}};
        });
        res.set_content(result.dump(), "application/json");
    });

    m_server->Post("/api/export/stl", [this](const httplib::Request &req, httplib::Response &res) {
        auto result = run_on_main([this, &req]() -> json {
            auto body = parse_body(req);
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            auto &doc = core.get_current_document();
            auto path = body.at("path").get<std::string>();

            UUID group_uu;
            if (body.contains("group"))
                group_uu = UUID(body.at("group").get<std::string>());
            else
                group_uu = core.get_current_group();

            auto &group = doc.get_group(group_uu);
            if (auto gr = dynamic_cast<const IGroupSolidModel *>(&group)) {
                auto model = gr->get_solid_model();
                if (!model)
                    return json{{"error", "group has no solid model"}};
                model->export_stl(path);
            }
            else {
                return json{{"error", "group does not have a solid model"}};
            }
            return {{"status", "ok"}, {"path", path}};
        });
        res.set_content(result.dump(), "application/json");
    });

    // ==================== UNDO/REDO ====================
    m_server->Post("/api/undo", [this](const httplib::Request &, httplib::Response &res) {
        auto result = run_on_main([this]() -> json {
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            if (!core.can_undo())
                return json{{"error", "nothing to undo"}};
            core.undo();
            m_win.canvas_update();
            return {{"status", "ok"}};
        });
        res.set_content(result.dump(), "application/json");
    });

    m_server->Post("/api/redo", [this](const httplib::Request &, httplib::Response &res) {
        auto result = run_on_main([this]() -> json {
            auto &core = m_win.get_core();
            if (!core.has_documents())
                return json{{"error", "no document open"}};
            if (!core.can_redo())
                return json{{"error", "nothing to redo"}};
            core.redo();
            m_win.canvas_update();
            return {{"status", "ok"}};
        });
        res.set_content(result.dump(), "application/json");
    });
}

} // namespace dune3d
