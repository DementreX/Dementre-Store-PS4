#pragma once
#include "store.hpp"
#include <array>
#include <optional>
namespace dementre {
enum class Tab {Catalog, Discovered, Queue, Sources, Settings};
enum class Input {Left,Right,Up,Down,Confirm,Secondary,Refresh,Back,PageUp,PageDown,Options,Touch};
struct Row {std::string title,subtitle,details;};
struct UiModel {
 Tab tab=Tab::Catalog; std::size_t selected=0; bool busy=false,exit=false; std::string status="Ready"; std::string firmware="12.02";
 Snapshot data;
 std::filesystem::path root;
 explicit UiModel(std::filesystem::path root_,std::string fw):firmware(std::move(fw)),root(std::move(root_)){}
 std::vector<Row> rows() const;
 std::optional<std::vector<std::string>> input(Input input);
 void replace(Snapshot next);
 void finish(Result r);
 std::string actions() const;
};
}
