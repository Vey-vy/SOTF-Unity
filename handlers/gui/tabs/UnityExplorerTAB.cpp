#include "pch-il2cpp.h"

#define IMGUI_DEFINE_MATH_OPERATORS

#include <iostream>
#include <vector> 
#include <map>
#include <imgui/imgui.h>
#include <imgui/imgui_internal.h>
#include "gui/tabs/UnityExplorerTAB.h"
#include "gui/GUITheme.h" 
#include <helpers.h>
#include <algorithm>
#include <stack>
#include <hooks/DirectX.h>
#include <fstream>
#include <filesystem>

#include "Il2CppResolver.h"

struct HierarchyNode {
	Il2CppObject* ptr;
	std::string name;
	bool isActive;
	std::vector<HierarchyNode> children;
};

struct InspectorHistoryItem {
	Il2CppObject* ptr;
	bool isClassView;
	uint32_t gcHandle;
};

static std::stack<InspectorHistoryItem> inspectionHistory;


static std::string exportStatusMsg = "";
static float exportStatusTimer = 0.0f;

static Il2CppObject* selectedGameObject = nullptr;
static uint32_t currentSelectionHandle = 0;
static bool isRawClassView = false; //
static int explorerMode = 0; // 0: Hierarchy, 1: Class Search

static std::map<std::string, std::vector<HierarchyNode>> cachedTree;
static char searchFilter[128] = "";
static bool needsRefresh = true;
static bool showInactive = false;

static char classSearchFilter[128] = "";
static std::vector<Il2CppClass*> searchResults;

static std::map<const MethodInfo*, std::vector<std::string>> methodParamBuffers;
static std::map<const MethodInfo*, std::string> methodLastResults;

void UnityExplorerTAB::Reset()
{
	cachedTree.clear();
	searchResults.clear();
	methodParamBuffers.clear();
	methodLastResults.clear();

	while (!inspectionHistory.empty()) {
		if (inspectionHistory.top().gcHandle != 0) {
			il2cpp_gchandle_free(inspectionHistory.top().gcHandle);
		}
		inspectionHistory.pop();
	}

	if (currentSelectionHandle != 0) {
		il2cpp_gchandle_free(currentSelectionHandle);
		currentSelectionHandle = 0;
	}

	selectedGameObject = nullptr;
	isRawClassView = false;
	needsRefresh = true;

	memset(searchFilter, 0, sizeof(searchFilter));
	memset(classSearchFilter, 0, sizeof(classSearchFilter));
}

HierarchyNode BuildCache(Il2CppObject* go, int depth = 0) {

	if (depth > 50 || !Resolver::Protection::IsAlive(go)) return { nullptr, "Dead/Too Deep", false, {} };

	static Il2CppClass* goClass = Resolver::FindClass("UnityEngine", "GameObject");
	static Il2CppClass* trClass = Resolver::FindClass("UnityEngine", "Transform");

	static const MethodInfo* getName = il2cpp_class_get_method_from_name(goClass, "get_name", 0);
	static const MethodInfo* getActive = il2cpp_class_get_method_from_name(goClass, "get_activeInHierarchy", 0);
	static const MethodInfo* getTransform = il2cpp_class_get_method_from_name(goClass, "get_transform", 0);
	static const MethodInfo* getChildCount = il2cpp_class_get_method_from_name(trClass, "get_childCount", 0);
	static const MethodInfo* getChild = il2cpp_class_get_method_from_name(trClass, "GetChild", 1);
	static const MethodInfo* getGO = il2cpp_class_get_method_from_name(trClass, "get_gameObject", 0);

	HierarchyNode node;
	node.ptr = go;

	Il2CppString* nStr = (Il2CppString*)Resolver::Protection::SafeRuntimeInvoke(getName, go, nullptr);
	node.name = nStr ? il2cppi_to_string(nStr) : "Unnamed";

	Il2CppObject* resActive = Resolver::Protection::SafeRuntimeInvoke(getActive, go, nullptr);
	node.isActive = resActive ? *static_cast<bool*>(il2cpp_object_unbox(resActive)) : true;

	Il2CppObject* transform = Resolver::Protection::SafeRuntimeInvoke(getTransform, go, nullptr);
	if (transform) {
		Il2CppObject* resCount = Resolver::Protection::SafeRuntimeInvoke(getChildCount, transform, nullptr);
		int count = resCount ? *static_cast<int*>(il2cpp_object_unbox(resCount)) : 0;

		for (int i = 0; i < count; i++) {
			void* p[] = { &i };
			Il2CppObject* childTr = Resolver::Protection::SafeRuntimeInvoke(getChild, transform, p);
			if (childTr) {
				Il2CppObject* childGO = Resolver::Protection::SafeRuntimeInvoke(getGO, childTr, nullptr);
				if (childGO && Resolver::Protection::IsAlive(childGO)) {
					node.children.push_back(BuildCache(childGO, depth + 1));
				}
			}
		}
	}
	return node;
}

void DrawCachedNode(const HierarchyNode& node) {
	if (!node.isActive && !showInactive) return;

	if (strlen(searchFilter) > 0) {
		std::string nName = node.name;
		std::string sFilter = searchFilter;
		std::transform(nName.begin(), nName.end(), nName.begin(), ::tolower);
		std::transform(sFilter.begin(), sFilter.end(), sFilter.begin(), ::tolower);
		if (nName.find(sFilter) == std::string::npos && node.children.empty()) return;
	}

	ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth;
	if (node.children.empty()) flags |= ImGuiTreeNodeFlags_Leaf;
	if (selectedGameObject == node.ptr) flags |= ImGuiTreeNodeFlags_Selected;

	if (!node.isActive) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.5f, 0.5f, 0.5f, 1.0f));

	ImGui::PushID(node.ptr);
	bool opened = ImGui::TreeNodeEx("##node", flags, "%s", node.name.c_str());
	ImGui::PopID();

	if (ImGui::IsItemClicked()) {
		if (Resolver::Protection::IsAlive(node.ptr)) {
			UnityExplorerTAB::Helpers::InspectObject(node.ptr);
		}
		else {
			needsRefresh = true;
		}
	}

	if (opened) {
		for (const auto& child : node.children) {
			DrawCachedNode(child);
		}
		ImGui::TreePop();
	}

	if (!node.isActive) ImGui::PopStyleColor();
}

void UnityExplorerTAB::Render() {
	il2cpp_thread_attach(il2cpp_domain_get());

	Helpers::DrawSelectedObjectHighlight();

	ImGui::BeginChild("TopBar", ImVec2(0, 45), true);

	if (ImGui::Button("Refresh")) needsRefresh = true;
	ImGui::SameLine();
	ImGui::Text("| Mode:"); ImGui::SameLine();
	ImGui::RadioButton("Hierarchy", &explorerMode, 0); ImGui::SameLine();
	ImGui::RadioButton("Class Browser", &explorerMode, 1);

	ImGui::SameLine(0, 20.0f); 

	if (explorerMode == 0) {
		ImGui::Checkbox("Show Inactive", &showInactive);
		ImGui::SameLine();
		ImGui::SetNextItemWidth(300.0f); 
		ImGui::InputTextWithHint("##hSearch", "Filter Hierarchy Objects...", searchFilter, 128);
	}
	else {
		ImGui::SetNextItemWidth(300.0f);
		bool enterPressed = ImGui::InputTextWithHint("##cSearch", "Search Assembly Class...", classSearchFilter, 128, ImGuiInputTextFlags_EnterReturnsTrue);
		ImGui::SameLine();

		bool goPressed = ImGui::Button("Go", ImVec2(60, 0));

		static char lastClassSearch[128] = "";
		bool textChanged = strcmp(classSearchFilter, lastClassSearch) != 0;
		bool autoSearch = (strlen(classSearchFilter) > 8 && textChanged);

		if (enterPressed || goPressed || autoSearch) {
			strcpy_s(lastClassSearch, classSearchFilter); 
			searchResults.clear();

			std::string filter = classSearchFilter;
			std::transform(filter.begin(), filter.end(), filter.begin(), ::tolower);

			auto domain = il2cpp_domain_get();
			size_t assembly_count = 0;
			const Il2CppAssembly** assemblies = il2cpp_domain_get_assemblies(domain, &assembly_count);

			if (assemblies) {
				for (size_t i = 0; i < assembly_count; ++i) {
					const Il2CppImage* image = il2cpp_assembly_get_image(assemblies[i]);
					if (!image) continue;

					size_t class_count = il2cpp_image_get_class_count(image);
					for (size_t j = 0; j < class_count; ++j) {
						Il2CppClass* klass = (Il2CppClass*)il2cpp_image_get_class(image, j);
						if (!klass) continue;

						std::string name = il2cpp_class_get_name(klass);
						std::string lowName = name;
						std::transform(lowName.begin(), lowName.end(), lowName.begin(), ::tolower);

						if (lowName.find(filter) != std::string::npos) {
							searchResults.push_back(klass);
						}
					}
				}
			}
		}
	}
	ImGui::EndChild();

	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(2.0f, 4.0f));
	ImGui::Columns(2, "UnityExplorerLayout", true);

	static bool initCol = true;
	if (initCol) { ImGui::SetColumnWidth(0, ImGui::GetWindowWidth() * 0.35f); initCol = false; }

	ImGui::PopStyleVar();

	ImGui::BeginChild("LeftPanelView");

	if (explorerMode == 0) {
		if (ImGui::BeginPopupContextWindow("HierarchyContext")) {
			if (ImGui::MenuItem("Create Empty GameObject")) {
				Il2CppClass* goClass = Resolver::FindClass("UnityEngine", "GameObject");
				if (goClass) {
					Il2CppObject* newGo = il2cpp_object_new(goClass);
					il2cpp_runtime_object_init(newGo);
					needsRefresh = true;
				}
			}
			ImGui::EndPopup();
		}

		if (needsRefresh) {
			cachedTree.clear();
			static Il2CppClass* resClass = Resolver::FindClass("UnityEngine", "Resources");
			static Il2CppClass* goClass = Resolver::FindClass("UnityEngine", "GameObject");
			static const MethodInfo* findObjects = il2cpp_class_get_method_from_name(resClass, "FindObjectsOfTypeAll", 1);

			Il2CppReflectionType* goType = (Il2CppReflectionType*)il2cpp_type_get_object(il2cpp_class_get_type(goClass));
			void* params[] = { goType };
			Il2CppArray* all = (Il2CppArray*)Resolver::Protection::SafeRuntimeInvoke(findObjects, nullptr, params);

			if (all) {
				static const MethodInfo* getTransform = il2cpp_class_get_method_from_name(goClass, "get_transform", 0);
				static Il2CppClass* trClass = Resolver::FindClass("UnityEngine", "Transform");
				static const MethodInfo* getParent = il2cpp_class_get_method_from_name(trClass, "get_parent", 0);

				for (uint32_t i = 0; i < il2cpp_array_length(all); i++) {
					Il2CppObject* go = GET_ARRAY_ELEMENT(all, i);
					if (!Resolver::Protection::IsAlive(go)) continue;

					Il2CppObject* tr = Resolver::Protection::SafeRuntimeInvoke(getTransform, go, nullptr);
					Il2CppObject* parent = tr ? Resolver::Protection::SafeRuntimeInvoke(getParent, tr, nullptr) : nullptr;

					if (!parent) {
						std::string sName = Resolver::Helpers::GetSceneName(go);
						cachedTree[sName].push_back(BuildCache(go));
					}
				}
			}
			needsRefresh = false;
		}

		for (auto const& [sceneName, nodes] : cachedTree) {
			if (ImGui::TreeNodeEx(sceneName.c_str(), ImGuiTreeNodeFlags_Framed | ImGuiTreeNodeFlags_DefaultOpen)) {
				for (const auto& node : nodes) DrawCachedNode(node);
				ImGui::TreePop();
			}
		}
	}
	else {
		for (auto klass : searchResults) {
			std::string name = il2cpp_class_get_name(klass);
			std::string ns = il2cpp_class_get_namespace(klass);

			ImGui::PushID(klass); 
			if (ImGui::Selectable((ns + "::" + name).c_str())) {
				Helpers::InspectClass(klass);
			}
			ImGui::PopID();
		}
	}
	ImGui::EndChild();

	ImGui::NextColumn();

	ImGui::BeginChild("InspectorView");
	Helpers::DrawInspector();
	ImGui::EndChild();

	ImGui::Columns(1);
}

void UnityExplorerTAB::Helpers::DrawInspector()
{
	if (!selectedGameObject || (!isRawClassView && !Resolver::Protection::IsValidIl2CppObject(selectedGameObject))) {
		ImGui::TextDisabled("Select an object to inspect.");
		if (selectedGameObject) {
			if (currentSelectionHandle != 0) il2cpp_gchandle_free(currentSelectionHandle);
			currentSelectionHandle = 0;
			selectedGameObject = nullptr;
		}
		return;
	}

	Il2CppObject* startObj = selectedGameObject; 
	Il2CppClass* klass = nullptr;

	bool readSuccess = Resolver::Protection::safe_call([&]() {
		if (isRawClassView) {
			klass = (Il2CppClass*)selectedGameObject;
		}
		else {
			Il2CppClass* objClass = il2cpp_object_get_class(selectedGameObject);
			static Il2CppClass* unityObjClass = Resolver::FindClass("UnityEngine", "Object");

			if (objClass && unityObjClass && il2cpp_class_is_assignable_from(unityObjClass, objClass)) {
				if (Resolver::Protection::IsAlive(selectedGameObject)) {
					klass = objClass;
				}
			}
			else {
				klass = objClass;
			}
		}
		});

	if (!readSuccess || !klass) {
		ImGui::TextColored(ImVec4(1, 0, 0, 1), "Error: Invalid Object or Class ptr.");
		if (ImGui::Button("Clear Selection")) {
			if (currentSelectionHandle != 0) il2cpp_gchandle_free(currentSelectionHandle);
			currentSelectionHandle = 0;
			selectedGameObject = nullptr;
		}
		return;
	}

	if (!inspectionHistory.empty()) {
		if (ImGui::Button("< Back")) {
			bool foundValid = false;
			while (!inspectionHistory.empty()) {
				InspectorHistoryItem item = inspectionHistory.top();
				inspectionHistory.pop();

				Il2CppObject* targetPtr = item.ptr;
				bool isValid = false;

				if (item.isClassView) {
					isValid = true; 
				}
				else if (item.gcHandle != 0) {
					targetPtr = il2cpp_gchandle_get_target(item.gcHandle);

					if (targetPtr != nullptr) {
						isValid = true;
						Resolver::Protection::safe_call([&]() {
							Il2CppClass* objClass = il2cpp_object_get_class(targetPtr);
							static Il2CppClass* unityObjClass = Resolver::FindClass("UnityEngine", "Object");
							if (objClass && unityObjClass && il2cpp_class_is_assignable_from(unityObjClass, objClass)) {
								if (!Resolver::Protection::IsAlive(targetPtr)) isValid = false;
							}
							});
					}
				}

				if (isValid) {
					if (currentSelectionHandle != 0) il2cpp_gchandle_free(currentSelectionHandle);

					selectedGameObject = targetPtr;
					isRawClassView = item.isClassView;
					currentSelectionHandle = item.gcHandle;

					methodParamBuffers.clear();
					methodLastResults.clear();
					foundValid = true;
					break;
				}
				else {
					if (item.gcHandle != 0) il2cpp_gchandle_free(item.gcHandle);
				}
			}

			if (!foundValid && inspectionHistory.empty()) {
				if (currentSelectionHandle != 0) il2cpp_gchandle_free(currentSelectionHandle);
				currentSelectionHandle = 0;
				selectedGameObject = nullptr;
			}
			return; 
		}
		ImGui::SameLine();
	}

	if (ImGui::Button("Refresh")) needsRefresh = true;
	ImGui::SameLine();

	char addrBuf[64];
	sprintf_s(addrBuf, sizeof(addrBuf), "0x%p", selectedGameObject);
	if (ImGui::Button("Copy Addr")) Resolver::Helpers::CopyToClipboard(addrBuf);
	ImGui::SameLine();
	ImGui::TextDisabled("[%s]", addrBuf);

	if (isRawClassView) {
		static Il2CppClass* mbClass = Resolver::FindClass("UnityEngine", "MonoBehaviour");
		bool isMonoBehaviour = false;

		Resolver::Protection::safe_call([&]() {
			if (mbClass && klass) isMonoBehaviour = il2cpp_class_is_assignable_from(mbClass, klass);
			});

		ImGui::SameLine();
		if (!isMonoBehaviour) {
			ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.1f, 0.5f, 0.1f, 1.0f));
			if (ImGui::Button("Create Instance")) {
				Il2CppObject* newObj = il2cpp_object_new(klass);
				if (newObj) {
					il2cpp_runtime_object_init(newObj);
					InspectObject(newObj);
					return; 
				}
			}
			ImGui::PopStyleColor();
		}
		else {
			ImGui::TextDisabled("(MonoBehaviour)");
		}
	}

	ImGui::Separator();

	static Il2CppClass* goClass = Resolver::FindClass("UnityEngine", "GameObject");
	static Il2CppClass* compClass = Resolver::FindClass("UnityEngine", "Component");
	bool isGameObject = false;

	Resolver::Protection::safe_call([&]() {
		if (!isRawClassView && klass && goClass) {
			isGameObject = il2cpp_class_is_assignable_from(goClass, klass);
		}
		});

	if (isGameObject) {
		static const MethodInfo* getName = il2cpp_class_get_method_from_name(goClass, "get_name", 0);
		static const MethodInfo* setName = il2cpp_class_get_method_from_name(goClass, "set_name", 1);
		static const MethodInfo* getActive = il2cpp_class_get_method_from_name(goClass, "get_activeSelf", 0);
		static const MethodInfo* setActive = il2cpp_class_get_method_from_name(goClass, "SetActive", 1);
		static const MethodInfo* getTag = il2cpp_class_get_method_from_name(goClass, "get_tag", 0);
		static const MethodInfo* setTag = il2cpp_class_get_method_from_name(goClass, "set_tag", 1);
		static const MethodInfo* getLayer = il2cpp_class_get_method_from_name(goClass, "get_layer", 0);
		static const MethodInfo* setLayer = il2cpp_class_get_method_from_name(goClass, "set_layer", 1);

		Il2CppObject* resActive = Resolver::Protection::SafeRuntimeInvoke(getActive, selectedGameObject, nullptr);
		bool isCurrentActive = resActive ? *static_cast<bool*>(il2cpp_object_unbox(resActive)) : true;

		if (ImGui::Checkbox("##goActive", &isCurrentActive)) {
			void* p[] = { &isCurrentActive };
			Resolver::Protection::SafeRuntimeInvoke(setActive, selectedGameObject, p);
			needsRefresh = true;
		}

		ImGui::SameLine();
		Il2CppString* nStr = (Il2CppString*)Resolver::Protection::SafeRuntimeInvoke(getName, selectedGameObject, nullptr);
		std::string currentName = nStr ? il2cppi_to_string(nStr) : "Unnamed";
		char nameBuf[256];
		strncpy_s(nameBuf, currentName.c_str(), sizeof(nameBuf));

		ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - 10.0f);
		if (ImGui::InputText("##goName", nameBuf, sizeof(nameBuf), ImGuiInputTextFlags_EnterReturnsTrue)) {
			Il2CppString* newNameStr = il2cpp_string_new(nameBuf);
			void* p[] = { newNameStr };
			Resolver::Protection::SafeRuntimeInvoke(setName, selectedGameObject, p);
			needsRefresh = true;
		}

		ImGui::Spacing();
		Il2CppString* tStr = (Il2CppString*)Resolver::Protection::SafeRuntimeInvoke(getTag, selectedGameObject, nullptr);
		std::string currentTag = tStr ? il2cppi_to_string(tStr) : "Untagged";
		char tagBuf[128];
		strncpy_s(tagBuf, currentTag.c_str(), sizeof(tagBuf));

		ImGui::TextDisabled("Tag"); ImGui::SameLine();
		ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x * 0.4f);
		if (ImGui::InputText("##goTag", tagBuf, sizeof(tagBuf), ImGuiInputTextFlags_EnterReturnsTrue)) {
			Il2CppString* newTagStr = il2cpp_string_new(tagBuf);
			void* p[] = { newTagStr };
			Resolver::Protection::SafeRuntimeInvoke(setTag, selectedGameObject, p);
		}

		ImGui::SameLine();

		Il2CppObject* layerObj = Resolver::Protection::SafeRuntimeInvoke(getLayer, selectedGameObject, nullptr);
		int currentLayer = layerObj ? *(int*)il2cpp_object_unbox(layerObj) : 0;

		ImGui::TextDisabled("Layer"); ImGui::SameLine();
		ImGui::SetNextItemWidth(50.0f);
		if (ImGui::InputInt("##goLayer", &currentLayer, 0, 0)) {
			if (currentLayer < 0) currentLayer = 0;
			if (currentLayer > 31) currentLayer = 31;
			void* p[] = { &currentLayer };
			Resolver::Protection::SafeRuntimeInvoke(setLayer, selectedGameObject, p);
		}

		ImGui::SameLine();
		if (ImGui::Button("-", ImVec2(20, 0))) {
			currentLayer = (currentLayer > 0) ? currentLayer - 1 : 0;
			void* p[] = { &currentLayer };
			Resolver::Protection::SafeRuntimeInvoke(setLayer, selectedGameObject, p);
		}
		ImGui::SameLine();
		if (ImGui::Button("+", ImVec2(20, 0))) {
			currentLayer = (currentLayer < 31) ? currentLayer + 1 : 31;
			void* p[] = { &currentLayer };
			Resolver::Protection::SafeRuntimeInvoke(setLayer, selectedGameObject, p);
		}

		ImGui::Spacing();
		if (ImGui::Button("Add Component", ImVec2(ImGui::GetContentRegionAvail().x * 0.5f - 5.0f, 0))) {
			ImGui::OpenPopup("AddComponentPopup");
		}
		ImGui::SameLine();
		ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.8f, 0.2f, 0.2f, 1.0f));
		if (ImGui::Button("Destroy Object", ImVec2(ImGui::GetContentRegionAvail().x - 5.0f, 0))) {
			static const MethodInfo* destroyMethod = il2cpp_class_get_method_from_name(Resolver::FindClass("UnityEngine", "Object"), "Destroy", 1);
			void* p[] = { selectedGameObject };
			Resolver::Protection::SafeRuntimeInvoke(destroyMethod, nullptr, p);

			if (currentSelectionHandle != 0) il2cpp_gchandle_free(currentSelectionHandle);
			currentSelectionHandle = 0;
			selectedGameObject = nullptr;
			needsRefresh = true;
			ImGui::PopStyleColor();
			return; 
		}
		ImGui::PopStyleColor();

		if (ImGui::BeginPopup("AddComponentPopup")) {
			static char compSearch[128] = "";
			ImGui::InputTextWithHint("##cSearch", "Search Component...", compSearch, 128);
			ImGui::SameLine();
			static std::vector<Il2CppClass*> compResults;

			if (ImGui::Button("Search")) {
				compResults.clear();
				std::string filter = compSearch;
				std::transform(filter.begin(), filter.end(), filter.begin(), ::tolower);

				auto domain = il2cpp_domain_get();
				size_t assembly_count = 0;
				const Il2CppAssembly** assemblies = il2cpp_domain_get_assemblies(domain, &assembly_count);
				if (assemblies) {
					for (size_t i = 0; i < assembly_count; ++i) {
						const Il2CppImage* image = il2cpp_assembly_get_image(assemblies[i]);
						if (!image) continue;
						size_t class_count = il2cpp_image_get_class_count(image);
						for (size_t j = 0; j < class_count; ++j) {
							Il2CppClass* cKlass = (Il2CppClass*)il2cpp_image_get_class(image, j);
							if (!cKlass) continue;

							static Il2CppClass* baseCompClass = Resolver::FindClass("UnityEngine", "Component");
							if (!il2cpp_class_is_assignable_from(baseCompClass, cKlass)) continue;

							std::string name = il2cpp_class_get_name(cKlass);
							std::string lowName = name;
							std::transform(lowName.begin(), lowName.end(), lowName.begin(), ::tolower);
							if (lowName.find(filter) != std::string::npos) {
								compResults.push_back(cKlass);
							}
						}
					}
				}
			}

			ImGui::BeginChild("CompSearchList", ImVec2(350, 200), true);
			for (auto cKlass : compResults) {
				ImGui::PushID(cKlass);

				std::string name = il2cpp_class_get_name(cKlass);
				std::string ns = il2cpp_class_get_namespace(cKlass);
				std::string displayName = ns.empty() ? name : (ns + "::" + name);

				if (ImGui::Selectable(displayName.c_str())) {
					const MethodInfo* addCompMethod = nullptr;
					void* iter = nullptr;
					while (const MethodInfo* m = il2cpp_class_get_methods(goClass, &iter)) {
						if (strcmp(m->name, "AddComponent") == 0 && il2cpp_method_get_param_count(m) == 1) {
							const Il2CppType* pType = il2cpp_method_get_param(m, 0);
							Il2CppClass* pKlass = il2cpp_class_from_type(pType);
							if (pKlass && strcmp(pKlass->name, "Type") == 0) {
								addCompMethod = m;
								break;
							}
						}
					}

					if (addCompMethod) {
						Il2CppReflectionType* compRefType = (Il2CppReflectionType*)il2cpp_type_get_object(il2cpp_class_get_type(cKlass));
						void* p[] = { compRefType };
						Resolver::Protection::SafeRuntimeInvoke(addCompMethod, selectedGameObject, p);
						needsRefresh = true;
					}
					ImGui::CloseCurrentPopup();
				}
				ImGui::PopID();
			}
			ImGui::EndChild();
			ImGui::EndPopup();
		}

		ImGui::Separator();


		static char inspectorFilter[128] = "";
		ImGui::SetNextItemWidth(-1);
		ImGui::InputTextWithHint("##inspFilter", "Search Component, Field or Property...", inspectorFilter, 128);
		ImGui::Separator();

		std::string iFilter = inspectorFilter;
		std::transform(iFilter.begin(), iFilter.end(), iFilter.begin(), ::tolower);

		ImGui::BeginChild("CompScroll");

		static const MethodInfo* getComps = il2cpp_class_get_method_from_name(goClass, "GetComponents", 1);
		Il2CppReflectionType* compTypeObj = (Il2CppReflectionType*)il2cpp_type_get_object(il2cpp_class_get_type(compClass));
		void* pComps[] = { compTypeObj };
		Il2CppArray* components = (Il2CppArray*)Resolver::Protection::SafeRuntimeInvoke(getComps, selectedGameObject, pComps);

		if (components) {
			for (uint32_t i = 0; i < il2cpp_array_length(components); i++) {
				Il2CppObject* comp = GET_ARRAY_ELEMENT(components, i);
				if (!comp) continue;
				Il2CppClass* cKlass = il2cpp_object_get_class(comp);

				ImGui::PushID(comp);

				std::string compName = il2cpp_class_get_name(cKlass);
				float headerWidth = ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x - 20.0f;
				bool headerOpen = ImGui::CollapsingHeader(compName.c_str(), ImGuiTreeNodeFlags_AllowOverlap);

				ImGui::SameLine(ImGui::GetWindowWidth() - 35.0f);
				ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.8f, 0.2f, 0.2f, 1.0f));
				ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(1.0f, 0.3f, 0.3f, 1.0f));

				bool isTransform = (strcmp(compName.c_str(), "Transform") == 0 || strcmp(compName.c_str(), "RectTransform") == 0);
				if (isTransform) ImGui::BeginDisabled();

				if (ImGui::SmallButton("X##DeleteComp")) {
					static const MethodInfo* destroyMethod = il2cpp_class_get_method_from_name(Resolver::FindClass("UnityEngine", "Object"), "Destroy", 1);
					void* p[] = { comp };
					Resolver::Protection::SafeRuntimeInvoke(destroyMethod, nullptr, p);
					needsRefresh = true;
				}

				if (isTransform) ImGui::EndDisabled();
				ImGui::PopStyleColor(2);

				if (headerOpen) {
					ImGui::Indent();
					const MethodInfo* getEn = il2cpp_class_get_method_from_name(cKlass, "get_enabled", 0);
					const MethodInfo* setEn = il2cpp_class_get_method_from_name(cKlass, "set_enabled", 1);

					if (getEn && setEn) {
						Il2CppObject* resEn = Resolver::Protection::SafeRuntimeInvoke(getEn, comp, nullptr);
						bool isEnabled = Resolver::Protection::SafeUnbox<bool>(resEn, true);

						if (ImGui::Checkbox("Enabled", &isEnabled)) {
							void* params[] = { &isEnabled };
							Resolver::Protection::SafeRuntimeInvoke(setEn, comp, params);
						}
						ImGui::Separator();
					}

					void* fIter = nullptr;
					while (FieldInfo* f = il2cpp_class_get_fields(cKlass, &fIter)) {
						if (!iFilter.empty()) {
							std::string fName = il2cpp_field_get_name(f);
							std::transform(fName.begin(), fName.end(), fName.begin(), ::tolower);
							if (fName.find(iFilter) == std::string::npos) continue;
						}
						DrawField(comp, f);
						if (selectedGameObject != startObj) { ImGui::Unindent(); ImGui::PopID(); ImGui::EndChild(); return; }
					}

					ImGui::Spacing(); ImGui::TextDisabled("Properties");
					void* pIter = nullptr;
					while (const PropertyInfo* p = il2cpp_class_get_properties(cKlass, &pIter)) {
						if (!iFilter.empty()) {
							std::string pName = p->name;
							std::transform(pName.begin(), pName.end(), pName.begin(), ::tolower);
							if (pName.find(iFilter) == std::string::npos) continue;
						}
						DrawProperty(comp, p);
						if (selectedGameObject != startObj) { ImGui::Unindent(); ImGui::PopID(); ImGui::EndChild(); return; }
					}

					ImGui::Spacing();
					DrawMethods(comp, cKlass);
					ImGui::Unindent();
				}
				ImGui::PopID();
			}
		}
		ImGui::EndChild();
	}
	else {
		ImGui::TextColored(ImVec4(0.4f, 1.0f, 0.4f, 1.0f), "Class: %s", il2cpp_class_get_name(klass));
		ImGui::TextDisabled("Namespace: %s", il2cpp_class_get_namespace(klass));

		const char* singletonNames[] = { "instance", "Instance", "singleton", "_instance", "SharedInstance" };
		for (const char* sName : singletonNames) {
			FieldInfo* field = il2cpp_class_get_field_from_name(klass, sName);
			if (field && (field->type->attrs & 0x0010)) {
				int fTypeEnum = field->type->type;
				if (fTypeEnum == IL2CPP_TYPE_CLASS || fTypeEnum == IL2CPP_TYPE_OBJECT) {
					Il2CppObject* val = nullptr;
					il2cpp_field_static_get_value(field, &val);
					if (val && Resolver::Protection::IsValidIl2CppObject(val)) {
						ImGui::Separator();
						ImGui::TextColored(ImVec4(1, 0.8f, 0, 1), "[!] Found Singleton: %s", sName);
						ImGui::SameLine();
						if (ImGui::Button("Inspect Singleton")) {
							InspectObject(val);
							return; 
						}
					}
				}
			}
		}

		ImGui::Separator();
		static std::vector<Il2CppObject*> foundInstances;
		static bool showInstanceList = false;
		static Il2CppClass* lastSearchedClass = nullptr;

		if (lastSearchedClass != klass) {
			foundInstances.clear();
			showInstanceList = false;
			lastSearchedClass = klass;
		}

		if (ImGui::Button("Find Active Objects in Scene")) {
			foundInstances = Resolver::FindObjectsByType(klass);
			showInstanceList = true;
		}

		if (showInstanceList) {
			ImGui::Text("Found %d objects.", (int)foundInstances.size());
			if (!foundInstances.empty()) {
				ImGui::BeginChild("InstList", ImVec2(0, 120), true);
				for (size_t i = 0; i < foundInstances.size(); i++) {
					if (!Resolver::Protection::IsAlive(foundInstances[i])) continue;
					ImGui::PushID((int)i);
					if (ImGui::Button("Inspect")) {
						InspectObject(foundInstances[i]);
						ImGui::PopID();
						ImGui::EndChild();
						return; 
					}
					ImGui::SameLine();
					ImGui::Text("0x%p", foundInstances[i]);
					ImGui::PopID();
				}
				ImGui::EndChild();
			}
		}

		static Il2CppClass* tex2DClass = Resolver::FindClass("UnityEngine", "Texture2D");
		static Il2CppClass* spriteClass = Resolver::FindClass("UnityEngine", "Sprite");
		bool isTex2D = false, isSprite = false;

		Resolver::Protection::safe_call([&]() {
			if (tex2DClass && klass) isTex2D = il2cpp_class_is_assignable_from(tex2DClass, klass);
			if (spriteClass && klass) isSprite = il2cpp_class_is_assignable_from(spriteClass, klass);
			});

		if (isTex2D || isSprite) {
			Il2CppObject* texObj = selectedGameObject;

			if (isSprite) {
				static const MethodInfo* getTexMethod = il2cpp_class_get_method_from_name(spriteClass, "get_texture", 0);
				if (getTexMethod) texObj = Resolver::Protection::SafeRuntimeInvoke(getTexMethod, selectedGameObject, nullptr);
			}

			if (texObj) {
				static Il2CppClass* baseTexClass = Resolver::FindClass("UnityEngine", "Texture");
				static const MethodInfo* getNativePtr = il2cpp_class_get_method_from_name(baseTexClass, "GetNativeTexturePtr", 0);
				static const MethodInfo* getWidth = il2cpp_class_get_method_from_name(baseTexClass, "get_width", 0);
				static const MethodInfo* getHeight = il2cpp_class_get_method_from_name(baseTexClass, "get_height", 0);

				if (getNativePtr && getWidth && getHeight) {
					Il2CppObject* ptrObj = Resolver::Protection::SafeRuntimeInvoke(getNativePtr, texObj, nullptr);
					Il2CppObject* wObj = Resolver::Protection::SafeRuntimeInvoke(getWidth, texObj, nullptr);
					Il2CppObject* hObj = Resolver::Protection::SafeRuntimeInvoke(getHeight, texObj, nullptr);

					if (ptrObj && wObj && hObj) {
						void* nativePtr = *(void**)il2cpp_object_unbox(ptrObj);
						int width = *(int*)il2cpp_object_unbox(wObj);
						int height = *(int*)il2cpp_object_unbox(hObj);

						if (nativePtr && width > 0 && height > 0) {
							ImGui::Separator();
							ImGui::TextColored(ImVec4(1.0f, 0.5f, 1.0f, 1.0f), "Image Preview (%dx%d)", width, height);

							float maxWidth = ImGui::GetContentRegionAvail().x - 20.0f;
							if (maxWidth > 350.0f) maxWidth = 350.0f;

							float aspect = (float)width / (float)height;
							float drawWidth = (float)width;
							float drawHeight = (float)height;

							if (drawWidth > maxWidth) {
								drawWidth = maxWidth;
								drawHeight = drawWidth / aspect;
							}

							ImGui::BeginChild("TexPreview", ImVec2(drawWidth + 16, drawHeight + 16), true);

							static std::map<void*, ID3D11ShaderResourceView*> srvCache;
							ID3D11ShaderResourceView* srv = nullptr;

							if (srvCache.find(nativePtr) != srvCache.end()) {
								srv = srvCache[nativePtr];
							}
							else if (DirectX::pDevice) {
								Resolver::Protection::safe_call([&]() {
									IUnknown* pUnk = (IUnknown*)nativePtr;
									if (SUCCEEDED(pUnk->QueryInterface(__uuidof(ID3D11ShaderResourceView), (void**)&srv))) {
										srvCache[nativePtr] = srv;
									}
									else {
										ID3D11Texture2D* pTexture = nullptr;
										if (SUCCEEDED(pUnk->QueryInterface(__uuidof(ID3D11Texture2D), (void**)&pTexture))) {
											D3D11_TEXTURE2D_DESC desc;
											pTexture->GetDesc(&desc);

											D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc;
											ZeroMemory(&srvDesc, sizeof(srvDesc));
											srvDesc.Format = desc.Format;
											srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
											srvDesc.Texture2D.MipLevels = desc.MipLevels;
											srvDesc.Texture2D.MostDetailedMip = 0;

											DirectX::pDevice->CreateShaderResourceView(pTexture, &srvDesc, &srv);
											pTexture->Release();

											if (srv) srvCache[nativePtr] = srv;
										}
									}
									});
							}

							if (srv) {
								ImGui::Image((void*)srv, ImVec2(drawWidth, drawHeight), ImVec2(0, 1), ImVec2(1, 0));
							}
							else {
								ImGui::TextDisabled("DX11 Format Not Supported / Unreachable.");
							}

							ImGui::EndChild();

							ImGui::Spacing();
							if (ImGui::Button("Export PNG (If Readable)")) {
								Resolver::Protection::safe_call([&]() {
									static Il2CppClass* tex2DClass = Resolver::FindClass("UnityEngine", "Texture2D");
									const MethodInfo* isReadableMethod = il2cpp_class_get_method_from_name(tex2DClass, "get_isReadable", 0);

									bool readable = true; 
									if (isReadableMethod) {
										Il2CppObject* res = Resolver::Protection::SafeRuntimeInvoke(isReadableMethod, texObj, nullptr);
										if (res) readable = *(bool*)il2cpp_object_unbox(res);
									}

									if (!readable) {
										exportStatusMsg = "[!] Texture is Locked (Non-Readable). Use DDS!";
										exportStatusTimer = 4.0f;
										return;
									}

									static Il2CppClass* imgConvClass = Resolver::FindClass("UnityEngine", "ImageConversion");
									const MethodInfo* enc = nullptr;
									if (imgConvClass) enc = il2cpp_class_get_method_from_name(imgConvClass, "EncodeToPNG", 1);
									if (!enc) enc = il2cpp_class_get_method_from_name(tex2DClass, "EncodeToPNG", 0);

									if (enc) {
										void* argsEnc[1] = { texObj };
										Il2CppArray* png = (Il2CppArray*)Resolver::Protection::SafeRuntimeInvoke(enc, imgConvClass ? nullptr : texObj, imgConvClass ? argsEnc : nullptr);

										if (png) {
											std::filesystem::create_directories("exports/sprite");
											uint32_t len = il2cpp_array_length(png);
											std::string fName = "exports/sprite/Exported_" + std::to_string((uintptr_t)texObj) + ".png";
											std::ofstream out(fName, std::ios::binary);
											out.write((char*)png + 0x20, len);
											out.close();

											exportStatusMsg = "Sprite saved (PNG): " + fName;
											exportStatusTimer = 3.0f;
										}
										else {
											exportStatusMsg = "[!] PNG Encoding Failed (Format issue?).";
											exportStatusTimer = 3.0f;
										}
									}
									else {
										exportStatusMsg = "[!] EncodeToPNG not found.";
										exportStatusTimer = 3.0f;
									}
									});
							}

							ImGui::SameLine();
							if (ImGui::Button("Export DDS (Raw VRAM)")) {
								Resolver::Protection::safe_call([&]() {
									if (!DirectX::pDevice || !nativePtr) {
										exportStatusMsg = "[!] DX11 Device or NativePtr missing.";
										exportStatusTimer = 3.0f;
										return;
									}

									ID3D11Texture2D* pTexture = (ID3D11Texture2D*)nativePtr;
									D3D11_TEXTURE2D_DESC desc;
									pTexture->GetDesc(&desc);

									desc.Usage = D3D11_USAGE_STAGING;
									desc.BindFlags = 0;
									desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
									desc.MiscFlags = 0;

									ID3D11Texture2D* pStaging = nullptr;
									if (SUCCEEDED(DirectX::pDevice->CreateTexture2D(&desc, nullptr, &pStaging)) && pStaging) {
										ID3D11DeviceContext* pContext = nullptr;
										DirectX::pDevice->GetImmediateContext(&pContext);

										if (pContext) {
											pContext->CopyResource(pStaging, pTexture);

											D3D11_MAPPED_SUBRESOURCE mapped;
											if (SUCCEEDED(pContext->Map(pStaging, 0, D3D11_MAP_READ, 0, &mapped))) {
												std::filesystem::create_directories("exports/sprite");
												std::string fName = "exports/sprite/DX11_Export_" + std::to_string((uintptr_t)texObj) + ".dds";
												std::ofstream out(fName, std::ios::binary);

#pragma pack(push, 1)
												struct DDS_PIXELFORMAT {
													uint32_t dwSize; uint32_t dwFlags; uint32_t dwFourCC;
													uint32_t dwRGBBitCount; uint32_t dwRBitMask; uint32_t dwGBitMask; uint32_t dwBBitMask; uint32_t dwABitMask;
												};
												struct DDS_HEADER {
													uint32_t magic;
													uint32_t dwSize; uint32_t dwFlags;
													uint32_t dwHeight; uint32_t dwWidth;
													uint32_t dwPitchOrLinearSize; uint32_t dwDepth; uint32_t dwMipMapCount;
													uint32_t dwReserved1[11];
													DDS_PIXELFORMAT pf;
													uint32_t dwCaps; uint32_t dwCaps2; uint32_t dwCaps3; uint32_t dwCaps4;
													uint32_t dwReserved2;
												};
												struct DDS_HEADER_DXT10 {
													uint32_t dxgiFormat;
													uint32_t resourceDimension;
													uint32_t miscFlag; uint32_t arraySize; uint32_t miscFlags2;
												};
#pragma pack(pop)

												DDS_HEADER header = { 0 };
												DDS_HEADER_DXT10 dxt10 = { 0 };

												header.magic = 0x20534444; // "DDS "
												header.dwSize = 124;
												header.dwFlags = 0x1 | 0x2 | 0x4 | 0x1000;
												header.dwHeight = desc.Height;
												header.dwWidth = desc.Width;
												header.dwDepth = 1;
												header.dwMipMapCount = 1;
												header.pf.dwSize = 32;
												header.pf.dwFlags = 0x4;
												header.pf.dwFourCC = 0x30315844; // "DX10"
												header.dwCaps = 0x1000;

												dxt10.dxgiFormat = desc.Format;
												dxt10.resourceDimension = 3; // Texture2D
												dxt10.arraySize = 1;

												out.write((char*)&header, sizeof(header));
												out.write((char*)&dxt10, sizeof(dxt10));

												bool isCompressed = false;
												switch (desc.Format) {
												case DXGI_FORMAT_BC1_TYPELESS: case DXGI_FORMAT_BC1_UNORM: case DXGI_FORMAT_BC1_UNORM_SRGB:
												case DXGI_FORMAT_BC2_TYPELESS: case DXGI_FORMAT_BC2_UNORM: case DXGI_FORMAT_BC2_UNORM_SRGB:
												case DXGI_FORMAT_BC3_TYPELESS: case DXGI_FORMAT_BC3_UNORM: case DXGI_FORMAT_BC3_UNORM_SRGB:
												case DXGI_FORMAT_BC4_TYPELESS: case DXGI_FORMAT_BC4_UNORM: case DXGI_FORMAT_BC4_SNORM:
												case DXGI_FORMAT_BC5_TYPELESS: case DXGI_FORMAT_BC5_UNORM: case DXGI_FORMAT_BC5_SNORM:
												case DXGI_FORMAT_BC6H_TYPELESS: case DXGI_FORMAT_BC6H_UF16: case DXGI_FORMAT_BC6H_SF16:
												case DXGI_FORMAT_BC7_TYPELESS: case DXGI_FORMAT_BC7_UNORM: case DXGI_FORMAT_BC7_UNORM_SRGB:
													isCompressed = true; break;
												}

												uint32_t rowCount = isCompressed ? std::max<uint32_t>(1, (desc.Height + 3) / 4) : desc.Height;
												uint32_t rowPitch = mapped.RowPitch;

												uint8_t* pData = (uint8_t*)mapped.pData;
												for (uint32_t r = 0; r < rowCount; r++) {
													out.write((char*)(pData + r * rowPitch), rowPitch);
												}

												out.close();
												pContext->Unmap(pStaging, 0);

												exportStatusMsg = "Sprite saved (DDS): " + fName;
												exportStatusTimer = 3.0f;
											}
											else {
												exportStatusMsg = "[!] DX11 Map Failed.";
												exportStatusTimer = 3.0f;
											}
											pContext->Release();
										}
										pStaging->Release();
									}
									else {
										exportStatusMsg = "[!] Failed to create DX11 Staging Texture.";
										exportStatusTimer = 3.0f;
									}
									});
							}
						}
					}
				}
			}
		}

		static Il2CppClass* audioClipClass = Resolver::FindClass("UnityEngine", "AudioClip");
		bool isAudioClip = false;

		Resolver::Protection::safe_call([&]() {
			if (audioClipClass && klass) isAudioClip = il2cpp_class_is_assignable_from(audioClipClass, klass);
			});

		if (isAudioClip && !isRawClassView) {
			ImGui::Separator();
			ImGui::TextColored(ImVec4(0.2f, 1.0f, 0.5f, 1.0f), "Audio Player");

			if (ImGui::Button("Play Sound", ImVec2(120, 30))) {
				Resolver::Protection::safe_call([&]() {
					static Il2CppClass* audioSourceClass = Resolver::FindClass("UnityEngine", "AudioSource");
					static Il2CppClass* cameraClass = Resolver::FindClass("UnityEngine", "Camera");
					static Il2CppClass* transformClass = Resolver::FindClass("UnityEngine", "Transform");

					struct { float x, y, z; } pos = { 0, 0, 0 };

					static const MethodInfo* getMainCam = il2cpp_class_get_method_from_name(cameraClass, "get_main", 0);
					if (getMainCam) {
						Il2CppObject* mainCam = Resolver::Protection::SafeRuntimeInvoke(getMainCam, nullptr, nullptr);
						if (mainCam) {
							static const MethodInfo* getTransform = il2cpp_class_get_method_from_name(cameraClass, "get_transform", 0);
							Il2CppObject* camTr = getTransform ? Resolver::Protection::SafeRuntimeInvoke(getTransform, mainCam, nullptr) : nullptr;
							if (camTr) {
								static const MethodInfo* getPos = il2cpp_class_get_method_from_name(transformClass, "get_position", 0);
								Il2CppObject* posObj = getPos ? Resolver::Protection::SafeRuntimeInvoke(getPos, camTr, nullptr) : nullptr;
								if (posObj) pos = *(decltype(pos)*)il2cpp_object_unbox(posObj);
							}
						}
					}

					const MethodInfo* playMethod = nullptr;
					void* iter = nullptr;
					while (const MethodInfo* m = il2cpp_class_get_methods(audioSourceClass, &iter)) {
						if (strcmp(m->name, "PlayClipAtPoint") == 0 && il2cpp_method_get_param_count(m) == 2) {
							playMethod = m;
							break;
						}
					}

					if (playMethod) {
						void* args[] = { selectedGameObject, &pos };
						Resolver::Protection::SafeRuntimeInvoke(playMethod, nullptr, args);
					}
					});
			}

			ImGui::SameLine();
			if (ImGui::Button("Stop All Sounds", ImVec2(120, 30))) {
				Resolver::Protection::safe_call([&]() {
					static Il2CppClass* audioSourceClass = Resolver::FindClass("UnityEngine", "AudioSource");
					static const MethodInfo* stopMethod = il2cpp_class_get_method_from_name(audioSourceClass, "Stop", 0);
					if (stopMethod) {
						std::vector<Il2CppObject*> sources = Resolver::FindObjectsByType(audioSourceClass);
						for (auto src : sources) {
							if (Resolver::Protection::IsAlive(src)) {
								Resolver::Protection::SafeRuntimeInvoke(stopMethod, src, nullptr);
							}
						}
					}
					});
			}

			ImGui::SameLine();
			if (ImGui::Button("Export to WAV", ImVec2(120, 30))) {
				Resolver::Protection::safe_call([&]() {
					static const MethodInfo* mSamples = il2cpp_class_get_method_from_name(audioClipClass, "get_samples", 0);
					static const MethodInfo* mChannels = il2cpp_class_get_method_from_name(audioClipClass, "get_channels", 0);
					static const MethodInfo* mFreq = il2cpp_class_get_method_from_name(audioClipClass, "get_frequency", 0);
					static const MethodInfo* mGetData = il2cpp_class_get_method_from_name(audioClipClass, "GetData", 2);

					if (mSamples && mChannels && mFreq && mGetData) {
						int samples = Resolver::Protection::SafeUnbox<int>(Resolver::Protection::SafeRuntimeInvoke(mSamples, selectedGameObject, nullptr), 0);
						int channels = Resolver::Protection::SafeUnbox<int>(Resolver::Protection::SafeRuntimeInvoke(mChannels, selectedGameObject, nullptr), 0);
						int freq = Resolver::Protection::SafeUnbox<int>(Resolver::Protection::SafeRuntimeInvoke(mFreq, selectedGameObject, nullptr), 0);

						if (samples > 0 && channels > 0) {
							static Il2CppClass* floatClass = Resolver::FindClass("System", "Single");
							Il2CppArray* dataArr = il2cpp_array_new(floatClass, samples * channels);

							if (dataArr) {
								int offset = 0;
								void* args[] = { dataArr, &offset };
								Resolver::Protection::SafeRuntimeInvoke(mGetData, selectedGameObject, args);

								std::filesystem::create_directories("exports/audio");

								std::string fName = "exports/audio/ExportedAudio_" + std::to_string((uintptr_t)selectedGameObject) + ".wav";
								std::ofstream out(fName, std::ios::binary);

								out.write("RIFF", 4);
								uint32_t fileSize = 36 + (samples * channels * 2); out.write((char*)&fileSize, 4);
								out.write("WAVEfmt ", 8);
								uint32_t fmtSize = 16; short audioFmt = 1; out.write((char*)&fmtSize, 4); out.write((char*)&audioFmt, 2);
								short chans = channels; out.write((char*)&chans, 2);
								uint32_t sampleRate = freq; out.write((char*)&sampleRate, 4);
								uint32_t byteRate = freq * channels * 2; out.write((char*)&byteRate, 4);
								short blockAlign = channels * 2; out.write((char*)&blockAlign, 2);
								short bps = 16; out.write((char*)&bps, 2);
								out.write("data", 4);
								uint32_t dataSize = samples * channels * 2; out.write((char*)&dataSize, 4);

								float* fData = (float*)((char*)dataArr + 0x20);
								for (int i = 0; i < samples * channels; i++) {
									float f = fData[i];
									if (f > 1.0f) f = 1.0f; if (f < -1.0f) f = -1.0f;
									short pcm = (short)(f * 32767.0f);
									out.write((char*)&pcm, 2);
								}
								out.close();

								exportStatusMsg = "Audio saved: " + fName;
								exportStatusTimer = 3.0f;
							}
							else {
								exportStatusMsg = "[!] Failed to extract audio data.";
								exportStatusTimer = 3.0f;
							}
						}
					}
					});
			}
		}

		if (exportStatusTimer > 0.0f) {
			exportStatusTimer -= ImGui::GetIO().DeltaTime;
			ImGui::Separator();

			if (exportStatusMsg.find("[!]") != std::string::npos) {
				ImGui::TextColored(ImVec4(1.0f, 0.2f, 0.2f, 1.0f), "%s", exportStatusMsg.c_str());
			}
			else {
				ImGui::TextColored(ImVec4(0.2f, 1.0f, 0.2f, 1.0f), "[SUCCESS] %s", exportStatusMsg.c_str());
			}
		}

		ImGui::Separator();
		ImGui::BeginChild("RawScroll");

		void* fIter = nullptr;
		while (FieldInfo* f = il2cpp_class_get_fields(klass, &fIter)) {
			DrawField(isRawClassView ? nullptr : startObj, f);
			if (selectedGameObject != startObj) { ImGui::EndChild(); return; } 
		}

		ImGui::Spacing(); ImGui::TextDisabled("Properties");
		void* pIter = nullptr;
		while (const PropertyInfo* p = il2cpp_class_get_properties(klass, &pIter)) {
			DrawProperty(isRawClassView ? nullptr : startObj, p);
			if (selectedGameObject != startObj) { ImGui::EndChild(); return; } 
		}

		ImGui::Spacing();
		DrawMethods(isRawClassView ? nullptr : startObj, klass);

		ImGui::EndChild();
	}
}

void UnityExplorerTAB::Helpers::DrawObjectNode(Il2CppObject* gameObject)
{
	if (!Resolver::Protection::IsAlive(gameObject)) return;

	static Il2CppClass* goClass = Resolver::FindClass("UnityEngine", "GameObject");
	static const MethodInfo* getName = il2cpp_class_get_method_from_name(goClass, "get_name", 0);
	static const MethodInfo* getActive = il2cpp_class_get_method_from_name(goClass, "get_activeInHierarchy", 0);
	static const MethodInfo* getTransform = il2cpp_class_get_method_from_name(goClass, "get_transform", 0);

	Il2CppString* nameIl2Cpp = (Il2CppString*)il2cpp_runtime_invoke(getName, gameObject, nullptr, nullptr);
	bool isActive = Resolver::Protection::SafeUnbox<bool>(il2cpp_runtime_invoke(getActive, gameObject, nullptr, nullptr), false);

	if (!isActive) ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.5f, 0.5f, 0.5f, 1.0f));

	Il2CppObject* transform = il2cpp_runtime_invoke(getTransform, gameObject, nullptr, nullptr);
	int childCount = 0;
	if (transform) {
		static Il2CppClass* trClass = Resolver::FindClass("UnityEngine", "Transform");
		childCount = Resolver::Protection::SafeUnbox<int>(il2cpp_runtime_invoke(il2cpp_class_get_method_from_name(trClass, "get_childCount", 0), transform, nullptr, nullptr), 0);
	}

	ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_OpenOnArrow | ImGuiTreeNodeFlags_SpanAvailWidth;
	if (childCount == 0) flags |= ImGuiTreeNodeFlags_Leaf;
	if (selectedGameObject == gameObject) flags |= ImGuiTreeNodeFlags_Selected;

	bool opened = ImGui::TreeNodeEx((void*)gameObject, flags, "%s", nameIl2Cpp ? il2cppi_to_string(nameIl2Cpp).c_str() : "Unnamed");
	if (ImGui::IsItemClicked()) {
		InspectObject(gameObject);
	}

	if (opened) {
		if (childCount > 0) {
			static Il2CppClass* trClass = Resolver::FindClass("UnityEngine", "Transform");
			static const MethodInfo* getChild = il2cpp_class_get_method_from_name(trClass, "GetChild", 1);
			static const MethodInfo* getGO = il2cpp_class_get_method_from_name(trClass, "get_gameObject", 0);
			for (int i = 0; i < childCount; i++) {
				void* p[] = { &i };
				Il2CppObject* cTr = il2cpp_runtime_invoke(getChild, transform, p, nullptr);
				if (cTr) DrawObjectNode((Il2CppObject*)il2cpp_runtime_invoke(getGO, cTr, nullptr, nullptr));
			}
		}
		ImGui::TreePop();
	}
	if (!isActive) ImGui::PopStyleColor();
}

void UnityExplorerTAB::Helpers::InspectObject(Il2CppObject* obj)
{
	if (!obj || !Resolver::Protection::IsValidIl2CppObject(obj)) return;
	if (selectedGameObject == obj) return;

	if (selectedGameObject) {
		inspectionHistory.push({ selectedGameObject, isRawClassView, currentSelectionHandle });
	}

	selectedGameObject = obj;
	isRawClassView = false;

	currentSelectionHandle = il2cpp_gchandle_new(selectedGameObject, true);

	methodParamBuffers.clear();
	methodLastResults.clear();
}

void UnityExplorerTAB::Helpers::DrawField(Il2CppObject* obj, FieldInfo* field)
{
	if (!field) return;

	const char* fieldName = il2cpp_field_get_name(field);
	const Il2CppType* type = il2cpp_field_get_type(field);
	int typeEnum = type->type;
	bool isStatic = (type->attrs & 0x0010);
	bool hasValueAccess = (obj != nullptr) || isStatic;

	ImGui::PushID(field);

	ImGui::Columns(2, "FieldCols", true);
	static bool initWidth = true;
	if (initWidth) {
		ImGui::SetColumnWidth(0, ImGui::GetWindowWidth() * 0.45f);
		initWidth = false;
	}

	char* typeName = il2cpp_type_get_name(type);
	ImGui::TextColored(ImVec4(0.5f, 0.5f, 0.5f, 1.0f), "[%s]", typeName ? typeName : "???");
	if (typeName) il2cpp_free(typeName);

	ImGui::SameLine();
	if (isStatic) ImGui::TextColored(ImVec4(1.0f, 0.9f, 0.5f, 1.0f), "(S) %s", fieldName);
	else ImGui::Text("%s", fieldName);

	ImGui::NextColumn();
	ImGui::PushItemWidth(-1);

	if (!hasValueAccess) {
		ImGui::TextDisabled("null (Instance only)");
		ImGui::PopItemWidth();
		ImGui::Columns(1);
		ImGui::PopID();
		return;
	}

	switch (typeEnum) {
	case IL2CPP_TYPE_BOOLEAN: {
		bool val = false; Resolver::GetFieldValue(obj, field, &val);
		if (ImGui::Checkbox("##v", &val)) {
			if (isStatic) il2cpp_field_static_set_value(field, &val);
			else il2cpp_field_set_value(obj, field, &val);
		}
		break;
	}
	case IL2CPP_TYPE_I1: { // SByte
		int8_t val = 0; Resolver::GetFieldValue(obj, field, &val);
		int iVal = (int)val;
		if (ImGui::DragInt("##v", &iVal, 1, -128, 127)) {
			val = (int8_t)iVal;
			if (isStatic) il2cpp_field_static_set_value(field, &val);
			else il2cpp_field_set_value(obj, field, &val);
		}
		break;
	}
	case IL2CPP_TYPE_U1: { // Byte
		uint8_t val = 0; Resolver::GetFieldValue(obj, field, &val);
		int iVal = (int)val;
		if (ImGui::DragInt("##v", &iVal, 1, 0, 255)) {
			val = (uint8_t)iVal;
			if (isStatic) il2cpp_field_static_set_value(field, &val);
			else il2cpp_field_set_value(obj, field, &val);
		}
		break;
	}
	case IL2CPP_TYPE_I2: { // Short
		int16_t val = 0; Resolver::GetFieldValue(obj, field, &val);
		int iVal = (int)val;
		if (ImGui::DragInt("##v", &iVal, 1, -32768, 32767)) {
			val = (int16_t)iVal;
			if (isStatic) il2cpp_field_static_set_value(field, &val);
			else il2cpp_field_set_value(obj, field, &val);
		}
		break;
	}
	case IL2CPP_TYPE_U2: case IL2CPP_TYPE_CHAR: { // UShort / Char
		uint16_t val = 0; Resolver::GetFieldValue(obj, field, &val);
		int iVal = (int)val;
		if (ImGui::DragInt("##v", &iVal, 1, 0, 65535)) {
			val = (uint16_t)iVal;
			if (isStatic) il2cpp_field_static_set_value(field, &val);
			else il2cpp_field_set_value(obj, field, &val);
		}
		if (typeEnum == IL2CPP_TYPE_CHAR) {
			ImGui::SameLine(); ImGui::TextDisabled("'%c'", (char)val);
		}
		break;
	}
	case IL2CPP_TYPE_I4: { // Int
		int32_t val = 0; Resolver::GetFieldValue(obj, field, &val);
		if (ImGui::DragInt("##v", &val)) {
			if (isStatic) il2cpp_field_static_set_value(field, &val);
			else il2cpp_field_set_value(obj, field, &val);
		}
		break;
	}
	case IL2CPP_TYPE_U4: { // UInt
		uint32_t val = 0; Resolver::GetFieldValue(obj, field, &val);
		if (ImGui::DragScalar("##v", ImGuiDataType_U32, &val)) {
			if (isStatic) il2cpp_field_static_set_value(field, &val);
			else il2cpp_field_set_value(obj, field, &val);
		}
		break;
	}
	case IL2CPP_TYPE_I8: { // Long
		int64_t val = 0; Resolver::GetFieldValue(obj, field, &val);
		if (ImGui::DragScalar("##v", ImGuiDataType_S64, &val)) {
			if (isStatic) il2cpp_field_static_set_value(field, &val);
			else il2cpp_field_set_value(obj, field, &val);
		}
		break;
	}
	case IL2CPP_TYPE_U8: { // ULong
		uint64_t val = 0; Resolver::GetFieldValue(obj, field, &val);
		if (ImGui::DragScalar("##v", ImGuiDataType_U64, &val)) {
			if (isStatic) il2cpp_field_static_set_value(field, &val);
			else il2cpp_field_set_value(obj, field, &val);
		}
		break;
	}
	case IL2CPP_TYPE_R4: { // Float
		float val = 0; Resolver::GetFieldValue(obj, field, &val);
		if (ImGui::DragFloat("##v", &val, 0.05f)) {
			if (isStatic) il2cpp_field_static_set_value(field, &val);
			else il2cpp_field_set_value(obj, field, &val);
		}
		break;
	}
	case IL2CPP_TYPE_R8: { // Double
		double val = 0; Resolver::GetFieldValue(obj, field, &val);
		if (ImGui::DragScalar("##v", ImGuiDataType_Double, &val, 0.05f)) {
			if (isStatic) il2cpp_field_static_set_value(field, &val);
			else il2cpp_field_set_value(obj, field, &val);
		}
		break;
	}
	case IL2CPP_TYPE_I: case IL2CPP_TYPE_U: case IL2CPP_TYPE_PTR: { // IntPtr / Pointer
		uintptr_t val = 0; Resolver::GetFieldValue(obj, field, &val);
		ImGui::TextColored(ImVec4(0.4f, 0.8f, 1.0f, 1.0f), "0x%p", (void*)val);
		ImGui::SameLine();
		if (ImGui::SmallButton("Copy")) {
			char buf[64]; sprintf_s(buf, "0x%p", (void*)val);
			Resolver::Helpers::CopyToClipboard(buf);
		}
		break;
	}
	case IL2CPP_TYPE_VALUETYPE: {
		Il2CppClass* structKlass = il2cpp_class_from_type(type);
		if (!structKlass) break;
		std::string sName = structKlass->name;

		if (structKlass->enumtype) {
			uint64_t enumVal = 0; 
			if (isStatic) il2cpp_field_static_get_value(field, &enumVal);
			else il2cpp_field_get_value(obj, field, &enumVal);
			ImGui::TextColored(ImVec4(0.8f, 0.4f, 0.8f, 1.0f), "Enum Value: %llu", enumVal);
		}
		else if (sName == "Vector3") {
			app::Vector3 v; Resolver::GetFieldValue(obj, field, &v);
			if (ImGui::DragFloat3("##v3", &v.x, 0.1f)) {
				if (isStatic) il2cpp_field_static_set_value(field, &v);
				else il2cpp_field_set_value(obj, field, &v);
			}
		}
		else if (sName == "Vector2") {
			float v[2]; Resolver::GetFieldValue(obj, field, &v);
			if (ImGui::DragFloat2("##v2", v, 0.1f)) {
				if (isStatic) il2cpp_field_static_set_value(field, &v);
				else il2cpp_field_set_value(obj, field, &v);
			}
		}
		else if (sName == "Vector4" || sName == "Quaternion") {
			float v[4]; Resolver::GetFieldValue(obj, field, &v);
			if (ImGui::DragFloat4("##v4", v, 0.1f)) {
				if (isStatic) il2cpp_field_static_set_value(field, &v);
				else il2cpp_field_set_value(obj, field, &v);
			}
		}
		else if (sName == "Color") {
			float c[4]; Resolver::GetFieldValue(obj, field, &c);
			if (ImGui::ColorEdit4("##clr", c)) {
				if (isStatic) il2cpp_field_static_set_value(field, &c);
				else il2cpp_field_set_value(obj, field, &c);
			}
		}
		else if (sName == "Color32") {
			uint8_t c32[4]; Resolver::GetFieldValue(obj, field, &c32);
			float c[4] = { c32[0] / 255.0f, c32[1] / 255.0f, c32[2] / 255.0f, c32[3] / 255.0f };
			if (ImGui::ColorEdit4("##clr32", c)) {
				uint8_t newC32[4] = { (uint8_t)(c[0] * 255.0f), (uint8_t)(c[1] * 255.0f), (uint8_t)(c[2] * 255.0f), (uint8_t)(c[3] * 255.0f) };
				if (isStatic) il2cpp_field_static_set_value(field, &newC32);
				else il2cpp_field_set_value(obj, field, &newC32);
			}
		}
		else {
			if (ImGui::SmallButton("Inspect")) {
				size_t size = il2cpp_class_value_size(structKlass, nullptr);
				void* buffer = malloc(size);
				if (buffer) {
					if (isStatic) il2cpp_field_static_get_value(field, buffer);
					else il2cpp_field_get_value(obj, field, buffer);

					Il2CppObject* boxed = il2cpp_value_box(structKlass, buffer);
					if (boxed) InspectObject(boxed);

					free(buffer);
				}
			}
			ImGui::SameLine();
			ImGui::TextDisabled("{Struct: %s}", sName.c_str());
		}
		break;
	}
	case IL2CPP_TYPE_STRING: {
		Il2CppString* strObj = nullptr;
		Resolver::GetFieldValue(obj, field, &strObj);

		std::string currentStr = (strObj && strObj->chars) ? il2cppi_to_string(strObj) : "";
		char buf[512];
		strncpy_s(buf, currentStr.c_str(), sizeof(buf));
		buf[sizeof(buf) - 1] = '\0'; // Ensure null-termination for safety

		ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.9f, 0.6f, 0.2f, 1.0f));
		if (ImGui::InputText("##v", buf, sizeof(buf), ImGuiInputTextFlags_EnterReturnsTrue)) {
			Il2CppString* newStrObj = il2cpp_string_new(buf);
			if (isStatic) {
				il2cpp_field_static_set_value(field, newStrObj);
			}
			else {
				il2cpp_field_set_value(obj, field, newStrObj);
			}
		}
		ImGui::PopStyleColor();

		if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("Type and press 'Enter' to apply changes.");
		}
		break;
	}
	case IL2CPP_TYPE_CLASS:
	case IL2CPP_TYPE_OBJECT: {
		Il2CppObject* val = nullptr;
		Resolver::GetFieldValue(obj, field, &val);
		if (val && Resolver::Protection::IsValidIl2CppObject(val)) {
			if (ImGui::SmallButton("Inspect")) InspectObject(val);
			ImGui::SameLine();

			Il2CppClass* valClass = il2cpp_object_get_class(val);
			static Il2CppClass* unityEventBaseClass = Resolver::FindClass("UnityEngine.Events", "UnityEventBase");
			static Il2CppClass* delegateClass = Resolver::FindClass("System", "MulticastDelegate");

			bool isUnityEvent = unityEventBaseClass && il2cpp_class_is_assignable_from(unityEventBaseClass, valClass);
			bool isDelegate = delegateClass && il2cpp_class_is_assignable_from(delegateClass, valClass);

			static std::map<void*, std::string> quickInvokeFeedback;

			if (isUnityEvent || isDelegate) {
				ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.8f, 0.4f, 0.0f, 1.0f));
				if (ImGui::SmallButton(isUnityEvent ? "Fire Event" : "Invoke Delegate")) {
					const MethodInfo* invokeMethod = nullptr;
					void* iter = nullptr;
					while (const MethodInfo* m = il2cpp_class_get_methods(valClass, &iter)) {
						if (strcmp(m->name, "Invoke") == 0) {
							invokeMethod = m;
							break;
						}
					}

					if (invokeMethod) {
						int paramCount = il2cpp_method_get_param_count(invokeMethod);
						if (paramCount == 0) {
							Resolver::Protection::SafeRuntimeInvoke(invokeMethod, val, nullptr);
							quickInvokeFeedback[val] = "Triggered!";
						}
						else {
							quickInvokeFeedback[val] = "Needs Args (Click Inspect)";
						}
					}
					else {
						quickInvokeFeedback[val] = "Invoke method not found.";
					}
				}
				ImGui::PopStyleColor();

				if (ImGui::IsItemHovered()) {
					ImGui::SetTooltip("Quick trigger for parameterless events/actions.");
				}
				ImGui::SameLine();
			}

			if (ImGui::SmallButton("Copy")) {
				char buf[64]; sprintf_s(buf, "0x%p", val);
				Resolver::Helpers::CopyToClipboard(buf);
			}
			ImGui::SameLine();
			ImGui::TextDisabled("0x%p", val);

			if (quickInvokeFeedback.count(val)) {
				ImGui::SameLine();
				ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.2f, 1.0f), "[ %s ]", quickInvokeFeedback[val].c_str());
			}
		}
		else {
			ImGui::TextDisabled("null");
		}
		break;
	}
	case IL2CPP_TYPE_SZARRAY:
	case IL2CPP_TYPE_ARRAY:
	{
		Il2CppArray* arr = nullptr;
		Resolver::GetFieldValue(obj, field, &arr);

		if (arr && Resolver::Protection::IsValidIl2CppObject(arr)) {
			uint32_t len = il2cpp_array_length(arr);

			ImGui::TextColored(ImVec4(0.4f, 0.9f, 0.4f, 1.0f), "[Array: %d items]", len);
			ImGui::SameLine();

			if (ImGui::SmallButton("Copy Addr")) {
				char buf[64]; sprintf_s(buf, "0x%p", arr);
				Resolver::Helpers::CopyToClipboard(buf);
			}
			ImGui::SameLine();
			ImGui::TextDisabled("0x%p", arr);

			if (len > 0) {
				if (ImGui::TreeNode(arr, "Show Elements")) {
					Il2CppClass* arrClass = il2cpp_object_get_class((Il2CppObject*)arr);
					Il2CppClass* elemClass = il2cpp_class_get_element_class(arrClass);
					const Il2CppType* elemType = il2cpp_class_get_type(elemClass);
					size_t elemSize = il2cpp_class_value_size(elemClass, nullptr);

					for (uint32_t i = 0; i < len; i++) {
						if (i >= 200) { 
							ImGui::TextDisabled("... and %d more", len - 200);
							break;
						}

						ImGui::PushID(i);
						ImGui::Text("[%d]:", i);
						ImGui::SameLine();

						char* elemPtr = (char*)arr + 0x20 + (i * elemSize);

						if (elemType->type == IL2CPP_TYPE_CLASS ||
							elemType->type == IL2CPP_TYPE_OBJECT ||
							elemType->type == IL2CPP_TYPE_STRING ||
							elemType->type == IL2CPP_TYPE_SZARRAY)
						{
							Il2CppObject* elemObj = ((Il2CppObject**)((char*)arr + 0x20))[i];

							if (elemObj && Resolver::Protection::IsValidIl2CppObject(elemObj)) {
								if (elemType->type == IL2CPP_TYPE_STRING) {
									ImGui::TextColored(ImVec4(0.9f, 0.6f, 0.2f, 1.0f), "\"%s\"", il2cppi_to_string((Il2CppString*)elemObj).c_str());
								}
								else {
									if (ImGui::SmallButton("Inspect")) InspectObject(elemObj);
									ImGui::SameLine();
									ImGui::Text("0x%p", elemObj);
								}
							}
							else {
								ImGui::TextDisabled("null");
							}
						}
						else {
							if (elemType->type == IL2CPP_TYPE_I4 || elemType->type == IL2CPP_TYPE_U4) {
								ImGui::TextColored(ImVec4(1, 1, 0, 1), "%d", *(int*)elemPtr);
							}
							else if (elemType->type == IL2CPP_TYPE_R4) {
								ImGui::TextColored(ImVec4(1, 1, 0, 1), "%.3f", *(float*)elemPtr);
							}
							else if (elemType->type == IL2CPP_TYPE_BOOLEAN) {
								bool val = *(bool*)elemPtr;
								ImGui::TextColored(val ? ImVec4(0, 1, 0, 1) : ImVec4(1, 0, 0, 1), "%s", val ? "True" : "False");
							}
							else if (elemClass->enumtype) {
								ImGui::TextColored(ImVec4(0.8f, 0.4f, 0.8f, 1.0f), "Enum(%d)", *(int*)elemPtr);
							}
							else {
								if (ImGui::SmallButton("Inspect")) {
									Il2CppObject* boxedElem = il2cpp_value_box(elemClass, elemPtr);
									if (boxedElem) InspectObject(boxedElem);
								}
								ImGui::SameLine();
								ImGui::TextDisabled("{Struct: %s}", elemClass->name);
							}
						}

						ImGui::PopID();
					}
					ImGui::TreePop();
				}
			}
		}
		else {
			ImGui::TextDisabled("null");
		}
		break;
	}

	case IL2CPP_TYPE_GENERICINST:
	{
		Il2CppClass* pKlass = il2cpp_class_from_type(type);

		if (pKlass && Resolver::Helpers::IsValueType(pKlass)) {
			if (ImGui::SmallButton("Inspect")) {
				size_t size = il2cpp_class_value_size(pKlass, nullptr);
				void* buffer = malloc(size);
				if (buffer) {
					if (isStatic) il2cpp_field_static_get_value(field, buffer);
					else il2cpp_field_get_value(obj, field, buffer);
					Il2CppObject* boxed = il2cpp_value_box(pKlass, buffer);
					if (boxed) InspectObject(boxed);
					free(buffer);
				}
			}
			ImGui::SameLine();
			ImGui::TextDisabled("{Generic Struct: %s}", pKlass->name);
		}
		else {
			Il2CppObject* val = nullptr;
			Resolver::GetFieldValue(obj, field, &val);
			if (val && Resolver::Protection::IsValidIl2CppObject(val)) {
				if (ImGui::SmallButton("Inspect")) InspectObject(val);
				ImGui::SameLine();
				ImGui::TextDisabled("0x%p", val);
			}
			else {
				ImGui::TextDisabled("null");
			}
		}
		break;
	}
	default:
		ImGui::TextDisabled("?");
		break;
	}

	ImGui::PopItemWidth();
	ImGui::Columns(1);
	ImGui::PopID();
}

void UnityExplorerTAB::Helpers::DrawProperty(Il2CppObject* obj, const PropertyInfo* prop)
{
	if (!prop || !prop->get) return;

	const char* propName = prop->name;
	const Il2CppType* returnType = prop->get->return_type;
	int typeEnum = returnType->type;

	ImGui::PushID(prop);

	ImGui::Columns(2, "PropCols", true);
	static bool initPropWidth = true;
	if (initPropWidth) {
		ImGui::SetColumnWidth(0, ImGui::GetWindowWidth() * 0.35f);
		initPropWidth = false;
	}

	ImGui::TextColored(ImVec4(0.3f, 0.6f, 1.0f, 1.0f), "[P] %s", propName);

	ImGui::NextColumn();
	ImGui::PushItemWidth(-1);

	Il2CppObject* boxedVal = Resolver::Protection::SafeRuntimeInvoke(prop->get, obj, nullptr);

	if (!boxedVal) {
		ImGui::TextDisabled("null / exception");
		ImGui::PopItemWidth();
		ImGui::Columns(1);
		ImGui::PopID();
		return;
	}

	switch (typeEnum) {
	case IL2CPP_TYPE_BOOLEAN: {
		bool val = Resolver::Protection::SafeUnbox<bool>(boxedVal, false);
		if (ImGui::Checkbox("##v", &val) && prop->set) {
			void* p[] = { &val };
			Resolver::Protection::SafeRuntimeInvoke(prop->set, obj, p);
		}
		break;
	}
	case IL2CPP_TYPE_I1: case IL2CPP_TYPE_U1:
	case IL2CPP_TYPE_I2: case IL2CPP_TYPE_U2:
	case IL2CPP_TYPE_I4: {
		int32_t val = Resolver::Protection::SafeUnbox<int32_t>(boxedVal, 0);
		if (ImGui::DragInt("##v", &val) && prop->set) {
			void* p[] = { &val };
			Resolver::Protection::SafeRuntimeInvoke(prop->set, obj, p);
		}
		break;
	}
	case IL2CPP_TYPE_R4: {
		float val = Resolver::Protection::SafeUnbox<float>(boxedVal, 0.0f);
		if (ImGui::DragFloat("##v", &val, 0.05f) && prop->set) {
			void* p[] = { &val };
			Resolver::Protection::SafeRuntimeInvoke(prop->set, obj, p);
		}
		break;
	}
	case IL2CPP_TYPE_R8: {
		double val = Resolver::Protection::SafeUnbox<double>(boxedVal, 0.0);
		if (ImGui::DragScalar("##v", ImGuiDataType_Double, &val, 0.05f) && prop->set) {
			void* p[] = { &val };
			Resolver::Protection::SafeRuntimeInvoke(prop->set, obj, p);
		}
		break;
	}
	case IL2CPP_TYPE_STRING: {
		std::string currentStr = boxedVal ? il2cppi_to_string((Il2CppString*)boxedVal) : "";
		char buf[512];
		strncpy_s(buf, currentStr.c_str(), sizeof(buf));
		buf[sizeof(buf) - 1] = '\0'; // Ensure null-termination

		ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.9f, 0.6f, 0.2f, 1.0f));

		// Set read-only flag if there is no setter method
		ImGuiInputTextFlags flags = prop->set ? ImGuiInputTextFlags_EnterReturnsTrue : ImGuiInputTextFlags_ReadOnly;

		if (ImGui::InputText("##v", buf, sizeof(buf), flags)) {
			if (prop->set) {
				Il2CppString* newStrObj = il2cpp_string_new(buf);
				void* p[] = { newStrObj };
				Resolver::Protection::SafeRuntimeInvoke(prop->set, obj, p);
			}
		}
		ImGui::PopStyleColor();

		if (!prop->set && ImGui::IsItemHovered()) {
			ImGui::SetTooltip("This property is Read-Only.");
		}
		else if (ImGui::IsItemHovered()) {
			ImGui::SetTooltip("Type and press 'Enter' to apply changes.");
		}
		break;
	}
	case IL2CPP_TYPE_VALUETYPE: {
		Il2CppClass* structKlass = il2cpp_class_from_type(returnType);
		if (!structKlass) break;
		std::string sName = structKlass->name;

		if (sName == "Vector3") {
			app::Vector3 v = Resolver::Protection::SafeUnbox<app::Vector3>(boxedVal);
			if (ImGui::DragFloat3("##v3", &v.x, 0.1f) && prop->set) {
				void* p[] = { &v };
				Resolver::Protection::SafeRuntimeInvoke(prop->set, obj, p);
			}
			else if (!prop->set) {
				ImGui::Text("X: %.2f Y: %.2f Z: %.2f", v.x, v.y, v.z);
			}
		}
		else if (sName == "Vector2") {
			float v[2];
			memcpy(v, il2cpp_object_unbox(boxedVal), sizeof(float) * 2);
			if (ImGui::DragFloat2("##v2", v, 0.1f) && prop->set) {
				void* p[] = { v };
				Resolver::Protection::SafeRuntimeInvoke(prop->set, obj, p);
			}
			else if (!prop->set) {
				ImGui::Text("X: %.2f Y: %.2f", v[0], v[1]);
			}
		}
		else if (sName == "Quaternion" || sName == "Vector4") {
			app::Vector4 q = Resolver::Protection::SafeUnbox<app::Vector4>(boxedVal);
			if (ImGui::DragFloat4("##q", &q.x, 0.1f) && prop->set) {
				void* p[] = { &q };
				Resolver::Protection::SafeRuntimeInvoke(prop->set, obj, p);
			}
			else if (!prop->set) {
				ImGui::Text("X: %.2f Y: %.2f Z: %.2f W: %.2f", q.x, q.y, q.z, q.w);
			}
		}
		else if (sName == "Color") {
			float c[4];
			memcpy(c, il2cpp_object_unbox(boxedVal), sizeof(float) * 4);
			if (ImGui::ColorEdit4("##clr", c) && prop->set) {
				void* p[] = { c };
				Resolver::Protection::SafeRuntimeInvoke(prop->set, obj, p);
			}
			else if (!prop->set) ImGui::ColorEdit4("##clr", c, ImGuiColorEditFlags_NoInputs);
		}
		else if (sName == "Color32") {
			uint8_t c32[4];
			memcpy(c32, il2cpp_object_unbox(boxedVal), 4);
			float c[4] = { c32[0] / 255.0f, c32[1] / 255.0f, c32[2] / 255.0f, c32[3] / 255.0f };

			if (ImGui::ColorEdit4("##clr32", c) && prop->set) {
				uint8_t newC32[4] = { (uint8_t)(c[0] * 255), (uint8_t)(c[1] * 255), (uint8_t)(c[2] * 255), (uint8_t)(c[3] * 255) };
				void* p[] = { newC32 };
				Resolver::Protection::SafeRuntimeInvoke(prop->set, obj, p);
			}
			else if (!prop->set) ImGui::ColorEdit4("##clr32", c, ImGuiColorEditFlags_NoInputs);
		}
		else if (structKlass->enumtype) {
			int val = *(int*)il2cpp_object_unbox(boxedVal);
			ImGui::TextColored(ImVec4(0.8f, 0.4f, 0.8f, 1.0f), "Enum Value: %d", val);
		}
		else {
			if (ImGui::SmallButton("Inspect")) {
				InspectObject(boxedVal);
			}
			ImGui::SameLine();
			ImGui::TextDisabled("{Struct: %s}", sName.c_str());
		}
		break;
	}
	case IL2CPP_TYPE_CLASS:
	case IL2CPP_TYPE_OBJECT: {
		if (boxedVal && Resolver::Protection::IsValidIl2CppObject(boxedVal)) {
			if (ImGui::SmallButton("Inspect")) InspectObject(boxedVal);
			ImGui::SameLine();

			Il2CppClass* valClass = il2cpp_object_get_class(boxedVal);
			static Il2CppClass* unityEventBaseClass = Resolver::FindClass("UnityEngine.Events", "UnityEventBase");
			static Il2CppClass* delegateClass = Resolver::FindClass("System", "MulticastDelegate");

			bool isUnityEvent = unityEventBaseClass && il2cpp_class_is_assignable_from(unityEventBaseClass, valClass);
			bool isDelegate = delegateClass && il2cpp_class_is_assignable_from(delegateClass, valClass);

			static std::map<void*, std::string> quickInvokeFeedbackProp;

			if (isUnityEvent || isDelegate) {
				ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.8f, 0.4f, 0.0f, 1.0f));
				if (ImGui::SmallButton(isUnityEvent ? "Fire Event" : "Invoke Delegate")) {
					const MethodInfo* invokeMethod = nullptr;
					void* iter = nullptr;
					while (const MethodInfo* m = il2cpp_class_get_methods(valClass, &iter)) {
						if (strcmp(m->name, "Invoke") == 0) {
							invokeMethod = m;
							break;
						}
					}

					if (invokeMethod) {
						int paramCount = il2cpp_method_get_param_count(invokeMethod);
						if (paramCount == 0) {
							Resolver::Protection::SafeRuntimeInvoke(invokeMethod, boxedVal, nullptr);
							quickInvokeFeedbackProp[boxedVal] = "Triggered!";
						}
						else {
							quickInvokeFeedbackProp[boxedVal] = "Needs Args (Click Inspect)";
						}
					}
				}
				ImGui::PopStyleColor();
				ImGui::SameLine();
			}

			ImGui::TextDisabled("0x%p", boxedVal);

			if (quickInvokeFeedbackProp.count(boxedVal)) {
				ImGui::SameLine();
				ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.2f, 1.0f), "[ %s ]", quickInvokeFeedbackProp[boxedVal].c_str());
			}
		}
		else ImGui::TextDisabled("null");
		break;
	}
	}

	ImGui::PopItemWidth();
	ImGui::Columns(1);
	ImGui::PopID();
}

void UnityExplorerTAB::Helpers::DrawMethods(Il2CppObject* obj, Il2CppClass* klass)
{
	static char methodSearch[128] = "";
	static std::map<const MethodInfo*, std::string> methodStackTraces;

	ImGui::Separator();
	ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.0f, 1.0f), "Method Search:");
	ImGui::InputTextWithHint("##mSearch", "Filter methods by name...", methodSearch, 128);

	if (ImGui::CollapsingHeader("Methods (Advanced)", ImGuiTreeNodeFlags_DefaultOpen)) {
		ImGui::Indent();
		void* mIter = nullptr;

		while (const MethodInfo* method = il2cpp_class_get_methods(klass, &mIter)) {
			const char* mName = method->name;

			if (strlen(methodSearch) > 0 && !strstr(mName, methodSearch)) continue;
			if (strstr(mName, "get_") || strstr(mName, "set_") || strstr(mName, ".ctor")) continue;

			ImGui::PushID(method);

			bool isStatic = (method->flags & 0x0010);
			if (isStatic) {
				ImGui::TextColored(ImVec4(1.0f, 0.5f, 0.0f, 1.0f), "[Static]");
				ImGui::SameLine();
			}

			ImGui::TextColored(ImVec4(0.4f, 0.8f, 1.0f, 1.0f), "%s", mName);

			ImGui::SameLine();
			if (ImGui::SmallButton("Copy Addr")) {
				char addrBuf[64];
				sprintf_s(addrBuf, "0x%p", method->methodPointer);
				Resolver::Helpers::CopyToClipboard(addrBuf);
			}

			int paramCount = il2cpp_method_get_param_count(method);
			auto& buffers = methodParamBuffers[method];
			if (buffers.size() != (size_t)paramCount) buffers.resize(paramCount, "0");

			if (paramCount > 0) {
				ImGui::Indent();
				for (int i = 0; i < paramCount; i++) {
					const Il2CppType* pType = il2cpp_method_get_param(method, i);
					Il2CppClass* pKlass = il2cpp_class_from_type(pType);
					std::string pKlassName = pKlass ? pKlass->name : "Unknown";
					const char* pName = il2cpp_method_get_param_name(method, i);

					ImGui::PushID(i);

					if (pType->type == IL2CPP_TYPE_VALUETYPE && pKlassName == "Vector3") {
						float v[3] = { 0, 0, 0 };
						sscanf_s(buffers[i].c_str(), "%f,%f,%f", &v[0], &v[1], &v[2]);
						if (ImGui::DragFloat3("##v3", v, 0.1f)) {
							char b[128]; sprintf_s(b, "%.3f,%.3f,%.3f", v[0], v[1], v[2]);
							buffers[i] = b;
						}
					}
					else if (pType->type == IL2CPP_TYPE_VALUETYPE && pKlassName == "Color") {
						float c[4] = { 1, 1, 1, 1 };
						sscanf_s(buffers[i].c_str(), "%f,%f,%f,%f", &c[0], &c[1], &c[2], &c[3]);
						if (ImGui::ColorEdit4("##clr", c, ImGuiColorEditFlags_NoInputs)) {
							char b[128]; sprintf_s(b, "%.3f,%.3f,%.3f,%.3f", c[0], c[1], c[2], c[3]);
							buffers[i] = b;
						}
					}
					else {
						bool isObj = (pType->type == IL2CPP_TYPE_CLASS || pType->type == IL2CPP_TYPE_OBJECT);
						ImGui::SetNextItemWidth(isObj ? 140.0f : 200.0f);

						char buf[512];
						strncpy_s(buf, buffers[i].c_str(), sizeof(buf) - 1);
						if (ImGui::InputText("##v", buf, sizeof(buf))) buffers[i] = buf;

						if (isObj) {
							ImGui::SameLine();
							if (ImGui::Button("Paste")) {
								const char* clip = ImGui::GetClipboardText();
								if (clip) buffers[i] = clip;
							}

							// --- SMART RESOLVER MENU ---
							ImGui::SameLine();
							ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.2f, 0.5f, 0.8f, 1.0f));
							if (ImGui::Button("Resolve...")) {
								ImGui::OpenPopup("ResolvePopup");
							}
							ImGui::PopStyleColor();

							if (ImGui::BeginPopup("ResolvePopup")) {
								ImGui::TextColored(ImVec4(1.0f, 0.8f, 0.0f, 1.0f), "Target Type: %s", pKlassName.c_str());
								ImGui::Separator();

								bool typeMatch = false;
								if (selectedGameObject && pKlass) {
									Il2CppClass* selClass = il2cpp_object_get_class(selectedGameObject);
									if (selClass && il2cpp_class_is_assignable_from(pKlass, selClass)) {
										typeMatch = true;
									}
								}

								if (typeMatch) {
									if (ImGui::MenuItem("Use Inspected Object")) {
										char addrBuf[64];
										sprintf_s(addrBuf, "0x%p", selectedGameObject);
										buffers[i] = addrBuf;
									}
								}
								else {
									ImGui::TextDisabled("Inspected object type mismatch");
								}

								// 2. Search memory for active instance
								if (ImGui::MenuItem("Find Active Instance")) {
									std::vector<Il2CppObject*> found = Resolver::FindObjectsByType(pKlass);
									if (!found.empty() && found[0]) {
										char addrBuf[64];
										sprintf_s(addrBuf, "0x%p", found[0]);
										buffers[i] = addrBuf;
									}
									else {
										buffers[i] = "0"; 
									}
								}

								bool canInstantiate = pKlass && !il2cpp_class_is_abstract(pKlass) && !il2cpp_class_is_interface(pKlass);
								if (canInstantiate) {
									if (ImGui::MenuItem("Create New Instance (.ctor)")) {
										Il2CppObject* newObj = il2cpp_object_new(pKlass);
										if (newObj) {
											il2cpp_runtime_object_init(newObj);
											char addrBuf[64];
											sprintf_s(addrBuf, "0x%p", newObj);
											buffers[i] = addrBuf;
										}
									}
								}
								else {
									ImGui::TextDisabled("Cannot Instantiate (Abstract/Interface)");
								}

								ImGui::EndPopup();
							}
						}
					}

					ImGui::SameLine();
					ImGui::TextDisabled("%s (%s%s)", pName ? pName : "arg", (pType->byref ? "ref/out " : ""), pKlassName.c_str());
					ImGui::PopID();
				}
				ImGui::Unindent();
			}

			if (ImGui::Button("Invoke")) {
				std::vector<void*> params(paramCount);
				std::vector<std::vector<uint8_t>> valTypeBuffers(paramCount);

				for (int i = 0; i < paramCount; i++) {
					const Il2CppType* pType = il2cpp_method_get_param(method, i);
					Il2CppClass* pKlass = il2cpp_class_from_type(pType);
					int tEnum = pType->type;

					size_t typeSize = pKlass ? il2cpp_class_value_size(pKlass, nullptr) : 8;
					if (typeSize < 8) typeSize = 8;
					valTypeBuffers[i].resize(typeSize, 0);
					void* bufferPtr = valTypeBuffers[i].data();

					switch (tEnum) {
					case IL2CPP_TYPE_I1: case IL2CPP_TYPE_U1:
					case IL2CPP_TYPE_I2: case IL2CPP_TYPE_U2:
					case IL2CPP_TYPE_I4: case IL2CPP_TYPE_U4:
					case IL2CPP_TYPE_I8: case IL2CPP_TYPE_U8: {
						uint64_t val = 0;
						try { val = std::stoull(buffers[i].empty() ? "0" : buffers[i]); }
						catch (...) {}
						memcpy(bufferPtr, &val, sizeof(uint64_t));
						params[i] = bufferPtr;
						break;
					}
					case IL2CPP_TYPE_R4: {
						float val = 0.0f;
						try { val = std::stof(buffers[i].empty() ? "0" : buffers[i]); }
						catch (...) {}
						memcpy(bufferPtr, &val, sizeof(float));
						params[i] = bufferPtr;
						break;
					}
					case IL2CPP_TYPE_BOOLEAN: {
						bool val = (buffers[i] == "1" || buffers[i] == "true" || buffers[i] == "True");
						memcpy(bufferPtr, &val, sizeof(bool));
						params[i] = bufferPtr;
						break;
					}
					case IL2CPP_TYPE_STRING: {
						params[i] = il2cpp_string_new(buffers[i].c_str());
						break;
					}
					case IL2CPP_TYPE_VALUETYPE: {
						std::string pKlassName = pKlass ? pKlass->name : "";
						if (pKlassName == "Vector3") {
							app::Vector3 v; sscanf_s(buffers[i].c_str(), "%f,%f,%f", &v.x, &v.y, &v.z);
							memcpy(bufferPtr, &v, sizeof(app::Vector3));
							params[i] = bufferPtr;
						}
						else if (pKlass && pKlass->enumtype) {
							int val = std::atoi(buffers[i].c_str());
							memcpy(bufferPtr, &val, sizeof(int));
							params[i] = bufferPtr;
						}
						else {
							uintptr_t addr = 0;
							try { addr = std::stoull(buffers[i], nullptr, 16); }
							catch (...) {}
							if (addr) { memcpy(bufferPtr, (void*)addr, typeSize); params[i] = bufferPtr; }
							else params[i] = nullptr;
						}
						break;
					}
					default: {
						uintptr_t addr = 0;
						try { addr = std::stoull(buffers[i], nullptr, 16); }
						catch (...) {}

						if (pType->byref) {
							memcpy(bufferPtr, &addr, sizeof(uintptr_t));
							params[i] = bufferPtr;
						}
						else {
							params[i] = (void*)addr;
						}
						break;
					}
					}
				}

				Il2CppException* exc = nullptr;
				Il2CppObject* res = nullptr;

				bool invokeSuccess = Resolver::Protection::safe_call([&]() {
					res = il2cpp_runtime_invoke(method, isStatic ? nullptr : obj, params.data(), &exc);
					});

				needsRefresh = true;

				if (!invokeSuccess) {
					methodLastResults[method] = "[!] CRASH PREVENTED. Invalid Memory/Parameters.";
					methodStackTraces[method] = "Native C++ Exception caught. Target memory is invalid or parameters are heavily mismatched.";
				}
				else if (exc) {
					std::string errMsg = "Unknown C# Exception";
					std::string stackTrace = "";

					Resolver::Protection::safe_call([&]() {
						Il2CppClass* excClass = il2cpp_object_get_class((Il2CppObject*)exc);
						const MethodInfo* getMsgMethod = il2cpp_class_get_method_from_name(excClass, "get_Message", 0);
						const MethodInfo* getStackMethod = il2cpp_class_get_method_from_name(excClass, "get_StackTrace", 0);

						if (!getMsgMethod) {
							Il2CppClass* baseExcClass = Resolver::FindClass("System", "Exception");
							if (baseExcClass) {
								getMsgMethod = il2cpp_class_get_method_from_name(baseExcClass, "get_Message", 0);
								getStackMethod = il2cpp_class_get_method_from_name(baseExcClass, "get_StackTrace", 0);
							}
						}

						if (getMsgMethod) {
							Il2CppString* msgStr = (Il2CppString*)il2cpp_runtime_invoke(getMsgMethod, (Il2CppObject*)exc, nullptr, nullptr);
							if (msgStr) errMsg = il2cppi_to_string(msgStr);
						}
						if (getStackMethod) {
							Il2CppString* stackStr = (Il2CppString*)il2cpp_runtime_invoke(getStackMethod, (Il2CppObject*)exc, nullptr, nullptr);
							if (stackStr) stackTrace = il2cppi_to_string(stackStr);
						}
						});

					methodLastResults[method] = "[Exception] " + errMsg;
					methodStackTraces[method] = stackTrace;

					std::cout << "[METHOD INVOKE ERROR] " << errMsg << "\n" << stackTrace << std::endl;
				}
				else {
					for (int i = 0; i < paramCount; i++) {
						const Il2CppType* pType = il2cpp_method_get_param(method, i);
						if (pType->byref) {
							if (pType->type == IL2CPP_TYPE_I4 || pType->type == IL2CPP_TYPE_U4 || pType->type == IL2CPP_TYPE_BOOLEAN || pType->type == IL2CPP_TYPE_R4) {
								float fVal = *(float*)params[i];
								int iVal = *(int*)params[i];
								if (pType->type == IL2CPP_TYPE_R4) buffers[i] = std::to_string(fVal);
								else buffers[i] = std::to_string(iVal);
							}
							else if (pType->type == IL2CPP_TYPE_CLASS || pType->type == IL2CPP_TYPE_OBJECT) {
								void* outPtr = *(void**)params[i];
								char addrBuf[64];
								sprintf_s(addrBuf, "0x%p", outPtr);
								buffers[i] = addrBuf;
							}
						}
					}

					const Il2CppType* retType = method->return_type;
					int rEnum = retType->type;

					if (rEnum == IL2CPP_TYPE_VOID) {
						methodLastResults[method] = "Void (State Updated)";
					}
					else if (!res) {
						methodLastResults[method] = "Null";
					}
					else {
						if (rEnum == IL2CPP_TYPE_I4 || rEnum == IL2CPP_TYPE_U4) {
							int val = *(int*)il2cpp_object_unbox(res);
							methodLastResults[method] = std::to_string(val);
						}
						else if (rEnum == IL2CPP_TYPE_BOOLEAN) {
							bool val = *(bool*)il2cpp_object_unbox(res);
							methodLastResults[method] = val ? "True" : "False";
						}
						else if (rEnum == IL2CPP_TYPE_R4) {
							float val = *(float*)il2cpp_object_unbox(res);
							methodLastResults[method] = std::to_string(val);
						}
						else if (rEnum == IL2CPP_TYPE_STRING) {
							methodLastResults[method] = "\"" + il2cppi_to_string((Il2CppString*)res) + "\"";
						}
						else if (rEnum == IL2CPP_TYPE_VALUETYPE) {
							Il2CppClass* retKlass = il2cpp_class_from_type(retType);
							if (std::string(retKlass->name) == "Vector3") {
								app::Vector3 v = *(app::Vector3*)il2cpp_object_unbox(res);
								char b[64]; sprintf_s(b, "V3(%.2f, %.2f, %.2f)", v.x, v.y, v.z);
								methodLastResults[method] = b;
							}
							else if (retKlass->enumtype) {
								int val = *(int*)il2cpp_object_unbox(res);
								char b[64]; sprintf_s(b, "Enum(%d)", val);
								methodLastResults[method] = b;
							}
							else methodLastResults[method] = "Struct Data";
						}
						else {
							char hx[64]; sprintf_s(hx, "0x%p", res);
							methodLastResults[method] = hx;
						}
					}
					methodStackTraces.erase(method);
				}
			}

			if (methodLastResults.count(method)) {
				ImGui::SameLine();

				bool isError = methodLastResults[method].find("[Exception]") != std::string::npos ||
					methodLastResults[method].find("[!]") != std::string::npos;

				if (isError) ImGui::TextColored(ImVec4(1.0f, 0.3f, 0.3f, 1.0f), "-> %s", methodLastResults[method].c_str());
				else ImGui::TextColored(ImVec4(0.0f, 1.0f, 0.0f, 1.0f), "-> %s", methodLastResults[method].c_str());

				if (isError && ImGui::IsItemHovered() && methodStackTraces.count(method) && !methodStackTraces[method].empty()) {
					ImGui::BeginTooltip();
					ImGui::TextColored(ImVec4(1.0f, 0.6f, 0.6f, 1.0f), "Exception Stack Trace:");
					ImGui::Separator();
					ImGui::TextUnformatted(methodStackTraces[method].c_str());
					ImGui::EndTooltip();
				}

				if (methodLastResults[method].find("0x") == 0) {
					ImGui::SameLine();
					if (ImGui::SmallButton("Inspect Result")) {
						try {
							uintptr_t addr = std::stoull(methodLastResults[method], nullptr, 16);
							InspectObject((Il2CppObject*)addr);
						}
						catch (...) {}
					}
				}
			}

			ImGui::Separator();
			ImGui::PopID();
		}
		ImGui::Unindent();
	}
}

void UnityExplorerTAB::Helpers::DrawClassSearch()
{
	ImGui::TextColored(ImVec4(1, 1, 0, 1), "Assembly Class Browser");
	ImGui::Separator();

	ImGui::SetNextItemWidth(-100);
	ImGui::InputTextWithHint("##ClassSearch", "Search Class Name...", classSearchFilter, 128);
	ImGui::SameLine();

	if (ImGui::Button("Search", ImVec2(80, 0))) {
		searchResults.clear();
		std::string filter = classSearchFilter;
		std::transform(filter.begin(), filter.end(), filter.begin(), ::tolower);

		auto domain = il2cpp_domain_get();
		size_t assembly_count;
		const Il2CppAssembly** assemblies = il2cpp_domain_get_assemblies(domain, &assembly_count);

		for (size_t i = 0; i < assembly_count; ++i) {
			const Il2CppImage* image = il2cpp_assembly_get_image(assemblies[i]);
			size_t class_count = il2cpp_image_get_class_count(image);
			for (size_t j = 0; j < class_count; ++j) {
				Il2CppClass* klass = (Il2CppClass*)il2cpp_image_get_class(image, j);
				std::string name = il2cpp_class_get_name(klass);
				std::string lower_name = name;
				std::transform(lower_name.begin(), lower_name.end(), lower_name.begin(), ::tolower);

				if (lower_name.find(filter) != std::string::npos) {
					searchResults.push_back(klass);
				}
			}
		}
	}

	ImGui::BeginChild("SearchList", ImVec2(0, 0), true);
	for (auto klass : searchResults) {
		std::string name = il2cpp_class_get_name(klass);
		std::string ns = il2cpp_class_get_namespace(klass);
		if (ImGui::Selectable((ns + "::" + name).c_str())) {
			InspectClass(klass); 
		}
	}
	ImGui::EndChild();
}

void UnityExplorerTAB::Helpers::InspectClass(Il2CppClass* klass)
{
	if (!klass) return;

	if (selectedGameObject) {
		inspectionHistory.push({ selectedGameObject, isRawClassView, currentSelectionHandle });
	}

	selectedGameObject = (Il2CppObject*)klass;
	isRawClassView = true; 
	currentSelectionHandle = 0;
}

void UnityExplorerTAB::Helpers::DrawVector3(const char* label, Il2CppObject* transform, const char* propName)
{
	app::Vector3 vec = Resolver::GetProperty<app::Vector3>(transform, propName);

	ImGui::Text("%s", label); ImGui::SameLine(80);
	ImGui::PushItemWidth(60.0f);

	bool changed = false;
	char idX[64], idY[64], idZ[64];
	sprintf_s(idX, "X##%s", label);
	sprintf_s(idY, "Y##%s", label);
	sprintf_s(idZ, "Z##%s", label);

	if (ImGui::DragFloat(idX, &vec.x, 0.1f)) changed = true; ImGui::SameLine();
	if (ImGui::DragFloat(idY, &vec.y, 0.1f)) changed = true; ImGui::SameLine();
	if (ImGui::DragFloat(idZ, &vec.z, 0.1f)) changed = true;

	if (changed) {
		Resolver::SetProperty<app::Vector3>(transform, propName, vec);
	}

	ImGui::PopItemWidth();
}

void UnityExplorerTAB::Helpers::DrawSelectedObjectHighlight()
{
	// Ensure an object is selected and it is currently alive in memory
	if (!selectedGameObject || !Resolver::Protection::IsAlive(selectedGameObject)) return;

	// Cache necessary Il2Cpp Classes
	static Il2CppClass* goClass = Resolver::FindClass("UnityEngine", "GameObject");
	static Il2CppClass* camClass = Resolver::FindClass("UnityEngine", "Camera");
	static Il2CppClass* trClass = Resolver::FindClass("UnityEngine", "Transform");
	static Il2CppClass* screenClass = Resolver::FindClass("UnityEngine", "Screen");

	if (!goClass || !camClass || !trClass || !screenClass) return;

	// Cache necessary MethodInfos
	static const MethodInfo* getMainCam = il2cpp_class_get_method_from_name(camClass, "get_main", 0);
	static const MethodInfo* getTransform = il2cpp_class_get_method_from_name(goClass, "get_transform", 0);
	static const MethodInfo* getPos = il2cpp_class_get_method_from_name(trClass, "get_position", 0);
	static const MethodInfo* w2s = il2cpp_class_get_method_from_name(camClass, "WorldToScreenPoint", 1);
	static const MethodInfo* getScreenHeight = il2cpp_class_get_method_from_name(screenClass, "get_height", 0);
	static const MethodInfo* getName = il2cpp_class_get_method_from_name(goClass, "get_name", 0);

	if (!getMainCam || !getTransform || !getPos || !w2s || !getScreenHeight) return;

	Il2CppObject* mainCam = Resolver::Protection::SafeRuntimeInvoke(getMainCam, nullptr, nullptr);
	if (!mainCam) return; // No active main camera found

	Il2CppObject* objTr = Resolver::Protection::SafeRuntimeInvoke(getTransform, selectedGameObject, nullptr);
	if (!objTr) return;

	Il2CppObject* posObj = Resolver::Protection::SafeRuntimeInvoke(getPos, objTr, nullptr);
	if (!posObj) return;
	app::Vector3 worldPos = *(app::Vector3*)il2cpp_object_unbox(posObj);

	void* w2sParams[] = { &worldPos };
	Il2CppObject* screenPosObj = Resolver::Protection::SafeRuntimeInvoke(w2s, mainCam, w2sParams);
	if (!screenPosObj) return;
	app::Vector3 screenPos = *(app::Vector3*)il2cpp_object_unbox(screenPosObj);

	if (screenPos.z <= 0.0f) return;

	Il2CppObject* screenHeightObj = Resolver::Protection::SafeRuntimeInvoke(getScreenHeight, nullptr, nullptr);
	int screenHeight = screenHeightObj ? *(int*)il2cpp_object_unbox(screenHeightObj) : (int)ImGui::GetIO().DisplaySize.y;

	float finalX = screenPos.x;
	float finalY = (float)screenHeight - screenPos.y;

	Il2CppString* nameStr = (Il2CppString*)Resolver::Protection::SafeRuntimeInvoke(getName, selectedGameObject, nullptr);
	std::string objName = nameStr ? il2cppi_to_string(nameStr) : "Selected Object";

	ImDrawList* drawList = ImGui::GetBackgroundDrawList();
	ImVec2 center(finalX, finalY);
	float crosshairSize = 8.0f;
	ImU32 espColor = IM_COL32(0, 255, 128, 255); // Neon Green

	drawList->AddLine(ImVec2(center.x - crosshairSize, center.y), ImVec2(center.x + crosshairSize, center.y), espColor, 2.0f);
	drawList->AddLine(ImVec2(center.x, center.y - crosshairSize), ImVec2(center.x, center.y + crosshairSize), espColor, 2.0f);

	char labelBuf[256];
	sprintf_s(labelBuf, "%s [%.1fm]", objName.c_str(), screenPos.z);

	drawList->AddText(ImVec2(center.x + crosshairSize + 3, center.y - 7), IM_COL32(0, 0, 0, 255), labelBuf);
	drawList->AddText(ImVec2(center.x + crosshairSize + 2, center.y - 8), espColor, labelBuf);
}
