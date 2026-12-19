#pragma once

#include "fir/types.hpp"
#include "step_checker.hpp"
#include <string>
#include <vector>

namespace printguard {

struct AssistSpecRecord {
    std::string canonical_code;
    std::string title;
    std::string status; // ACTIVE, SUPERSEDED, CANCELED, INACTIVE_FOR_NEW_DESIGN
    std::string superseded_by;
    std::string category;
    std::string allowed_materials; // "all" or CSV: "aluminum", "stainless,steel", etc.
    std::string process_type;
    bool nadcap_required = false;
    std::string notes;
};

class AssistGraph {
public:
    explicit AssistGraph(const std::string& sqlite_db_path);
    ~AssistGraph();

    bool is_open() const { return db_ != nullptr; }
    static std::string normalize_code(const std::string& raw);

    bool lookup(const std::string& raw_code, AssistSpecRecord& out) const;
    std::vector<fir::VerifyDiagnostic> verify_specs(const fir::PartSpec& part) const;
    fir::ProcessDAG compile_process_dag(
        const fir::PartSpec& part,
        const StepGeometrySummary* geom = nullptr) const;

private:
    void* db_ = nullptr; // sqlite3*
};

} // namespace printguard
