#include "app.h"
#include "companion.h"
#include "ui_widgets.h"
#include "ui_panels.h"
#include "ui_transfer.h"
#include "device_dokan.h"
#include "mcraw_projfs.h"
#include <algorithm>
#include <cctype>
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <Windows.h>
#include <shellapi.h>

namespace {
bool finished(BatchState state) {
    return state == BatchState::Completed || state == BatchState::Failed || state == BatchState::Stopped;
}

template<class Batches>
std::shared_ptr<TransferBatch> visibleTransfer(const Batches& batches) {
    for (const auto& batch : batches)
        if (!finished(batch->state.load()) && batch->waitingConflict && !batch->stopRequested) return batch;
    for (const auto& batch : batches) {
        const auto state = batch->state.load();
        if (state == BatchState::Running || state == BatchState::Paused ||
            state == BatchState::Verifying || state == BatchState::WaitingConflict) return batch;
    }
    for (const auto& batch : batches)
        if (!finished(batch->state.load())) return batch;
    return batches.empty() ? nullptr : batches.back();
}

const char* batchStateLabel(const TransferBatch& batch) {
    auto state = batch.state.load();
    if (!finished(state) && batch.disconnected) return "Waiting for phone";
    if (batch.waitingConflict) return "Needs a decision";
    switch (state) {
    case BatchState::Preparing: return "Scanning files";
    case BatchState::Queued: return "Queued";
    case BatchState::Running: return "Copying";
    case BatchState::Paused: return "Paused";
    case BatchState::Verifying: return "Checking files";
    case BatchState::Completed:
        return batch.errorSkippedFiles > 0 || batch.crcFailCount() > 0 ? "Completed with errors" : "Completed";
    case BatchState::Failed: return "Failed";
    case BatchState::Stopped: return "Cancelled";
    default: return "Needs a decision";
    }
}

std::string parentPath(const std::string& path) {
    auto pos = path.find_last_of("/\\");
    return pos == std::string::npos ? path : path.substr(0, pos);
}

std::wstring workspaceWide(const std::string& value) {
    int count = MultiByteToWideChar(CP_UTF8, 0, value.data(), (int)value.size(), nullptr, 0);
    std::wstring result(count, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, value.data(), (int)value.size(), result.data(), count);
    return result;
}
}

std::string App::deviceDisplayName(int slot) const {
    auto found = m_deviceDisplayNames.find(deviceSession(slot).serial);
    if (found != m_deviceDisplayNames.end() && !found->second.empty()) return found->second;
    if (!deviceSession(slot).serial.empty()) return deviceSession(slot).serial;
    return "Android device";
}

std::string App::panelDisplayName(const FilePanel& panel) const {
    if (panel.isConnections) return "Connections";
    if (!panel.pendingDeviceSerial.empty()) return panel.pendingDeviceName;
    return panel.isAndroid || panel.isApps ? deviceDisplayName(panel.deviceSlot) : "This PC";
}

bool App::panelAvailable(const FilePanel& panel) const {
    if (panel.isConnections || !panel.pendingDeviceSerial.empty()) return false;
    return !panel.isAndroid && !panel.isApps ||
        (deviceSession(panel.deviceSlot).connected && !deviceSession(panel.deviceSlot).rootRequestPending &&
            deviceSession(panel.deviceSlot).client.isServerRunning());
}

void App::renderDeviceRootButton(int slot, FilePanel* panel) {
    const float s = ui::scale();
    const ui::Tokens& t = ui::tok();
    auto& session = deviceSession(slot);
    bool pending = session.rootRequestPending;
    bool root = session.connected && session.client.useRoot();
    bool canChange = canChangeDeviceRoot(slot);
    const char* hint = pending ? "Approve the root request on your phone." :
        root ? "Root access is active. Browse the filesystem or disable root." :
        canChange ? "Request root access on this device and open /. The phone must already be rooted." :
        "Connect the device, finish its transfers and unmount its drive before changing root access.";
    const char* label = pending ? "ROOT..." : root ? "ROOT ON" : "ROOT";
    ImFont* font = ui::monoMedium();
    const float glyph = std::round(12 * s);
    const float h = std::round(22 * s);
    const float w = std::round(ui::textSize(font, font->FontSize, label).x + glyph + 5 * s + 16 * s);
    ImGui::BeginDisabled(pending || (!root && !canChange));
    const bool disabled = ui::itemDisabled();
    const ImVec2 p = ImGui::GetCursorScreenPos();
    const ImVec2 a(std::round(p.x), std::round(p.y));
    const bool pressed = ImGui::InvisibleButton("##RootButton", ImVec2(w, h));
    const bool hovered = ImGui::IsItemHovered() && !disabled;
    if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 b(a.x + w, a.y + h);
    ImVec4 ink;
    if (root) {
        draw->AddRectFilled(a, b, ui::col(hovered ? ui::shade(t.accent, 0.10f) : t.accent), 3 * s);
        ink = t.onAccent;
    } else {
        draw->AddRectFilled(a, b, ui::col(hovered ? t.hover : t.raised), 3 * s);
        draw->AddRect(a, b, ui::col(pending ? ui::alpha(t.accent, 0.6f) : t.borderStrong), 3 * s);
        ink = pending ? t.accent : disabled ? t.disabled : t.text2;
    }
    const float textW = ui::textSize(font, font->FontSize, label).x;
    const float startX = std::round(a.x + (w - textW - glyph - 5 * s) * 0.5f);
    ui::icon(ui::Icon::Shield, ImVec2(startX, std::round(a.y + (h - glyph) * 0.5f)), glyph, ui::col(ink));
    draw->AddText(font, font->FontSize, ImVec2(startX + glyph + std::round(5 * s), std::round(a.y + (h - font->FontSize) * 0.5f)), ui::col(ink), label);
    ui::tooltip(hint);
    if (pressed) {
        if (root) ImGui::OpenPopup("##RootActions");
        else requestDeviceRoot(slot, true, panel);
    }
    ImGui::EndDisabled();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6*s, 6*s));
    if (ImGui::BeginPopup("##RootActions")) {
        ui::sectionLabel("Root access is active");
        ImGui::Separator();
        if (panel && ui::menuItem("Open filesystem /")) navigateToDirectory(*panel, "/");
        if (ui::menuItem("Disable root access", nullptr, false, canChange)) requestDeviceRoot(slot, false);
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar();
}

// The workspace header moved into the title bar (renderTitleBar) and the status bar.
void App::renderWorkspaceHeader() {}

void App::renderWorkspaceToolbar() {
    const float s=ui::scale();
    const ui::Tokens& t=ui::tok();
    FilePanel& source=m_lastFocusedPanel==&m_leftPanel?m_leftPanel:m_rightPanel;
    FilePanel& destination=&source==&m_leftPanel?m_rightPanel:m_leftPanel;
    bool fileView=!source.isApps&&!source.isConnections;
    bool hasSelection=fileView&&!source.selectedIndices.empty();
    bool canTransfer=hasSelection&&panelAvailable(source)&&panelAvailable(destination)&&!destination.isApps;
    if (source.isAndroid&&destination.isAndroid&&source.deviceSlot==destination.deviceSlot) canTransfer=false;
    bool canMove=canTransfer&&!source.isAndroid&&!destination.isAndroid;
    const bool canRename=hasSelection&&source.selectedIndices.size()==1&&panelAvailable(source);
    const bool canDelete=hasSelection&&panelAvailable(source);
    const bool canCreate=fileView&&panelAvailable(source);

    const float height=std::round(44*s);
    const float h=ui::controlHeight();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(0,0));
    ImGui::PushStyleColor(ImGuiCol_ChildBg,t.canvas);
    ImGui::BeginChild("##WorkspaceToolbar",ImVec2(ImGui::GetContentRegionAvail().x,height),ImGuiChildFlags_None,ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleColor();ImGui::PopStyleVar();
    ImDrawList* draw=ImGui::GetWindowDrawList();
    const ImVec2 origin=ImGui::GetWindowPos();
    const float width=ImGui::GetWindowWidth();
    draw->AddLine(ImVec2(origin.x,origin.y+height-1),ImVec2(origin.x+width,origin.y+height-1),ui::col(t.border));
    const float pad=std::round(10*s);
    const float y=std::round(origin.y+(height-1-h)*0.5f);
    const float centerY=y+h*0.5f;

    // Measure the full layout first so narrow windows switch to icon buttons instead of clipping.
    ImFont* font=ui::medium();
    auto labelW=[&](const char* label,bool withIcon){return std::round(ui::textSize(font,font->FontSize,label).x+(withIcon?15*s+7*s+20*s:22*s));};
    std::string copyLabel="Copy to "+panelDisplayName(destination);
    const float compareW=labelW("Compare",true);
    const float copyW=std::min(std::round(260*s),labelW(copyLabel.c_str(),true));
    const std::string selection=hasSelection?std::to_string(source.selectedIndices.size())+" selected, "+formatSize(source.selectedFileSize()):std::string("No selection");
    ImFont* mono=ui::mono();
    const float selectionW=std::round(std::min(220*s,ui::textSize(mono,mono->FontSize,selection.c_str()).x));
    const float fullW=pad+selectionW+10*s+copyW+labelW("Move",true)+labelW("Rename",true)+labelW("Delete",true)+13*s+labelW("New folder",true)+h+16*s+compareW+pad;
    const bool compact=fullW>width;
    const bool tiny=compact&&(pad+copyW+h*5+13*s+compareW+pad+selectionW>width);

    float x=origin.x+pad;
    if(!tiny) {
        ui::drawTextCentered(ImVec2(x,0),centerY,selection,selectionW,ui::col(hasSelection?t.text2:t.dim),mono);
        x+=selectionW+std::round(10*s);
    }
    auto place=[&](float w){ImGui::SetCursorScreenPos(ImVec2(std::round(x),y));x+=w+std::round(2*s);};
    ImGui::BeginDisabled(!canTransfer);
    place(copyW);
    if(ui::button(copyLabel.c_str(),ui::Icon::Copy,ui::Appearance::Primary,ImVec2(copyW,h),
            source.isAndroid?"Copy selection (F7)":"Copy selection (F6)")) startWorkspaceTransfer(false);
    ImGui::EndDisabled();
    struct Action { const char* label; const char* id; ui::Icon icon; bool enabled; const char* hint; int which; };
    const Action actions[]={
        {"Move","##ToolbarMove",ui::Icon::Move,canMove,"Move between local folders",0},
        {"Rename","##ToolbarRename",ui::Icon::Pencil,canRename,"Rename (F2)",1},
        {"Delete","##ToolbarDelete",ui::Icon::Trash,canDelete,"Delete (Del)",2},
    };
    for(const auto& action:actions) {
        const float w=compact?h:labelW(action.label,true);
        ImGui::BeginDisabled(!action.enabled);
        place(w);
        std::string id=(compact?std::string():std::string(action.label))+action.id;
        if(ui::button(id.c_str(),action.icon,ui::Appearance::Quiet,ImVec2(w,h),action.hint)) {
            if(action.which==0) startWorkspaceTransfer(true);
            else if(action.which==1){m_contextPanel=&source;m_contextIndex=*source.selectedIndices.begin();strcpy_s(m_renameBuf,source.entryName(m_contextIndex).c_str());m_showRenamePopup=true;}
            else {m_contextPanel=&source;m_contextIndex=*source.selectedIndices.begin();m_deletePermanent=false;m_showDeleteConfirm=true;}
        }
        ImGui::EndDisabled();
    }
    // Separator between selection actions and folder actions.
    x+=std::round(5*s);
    draw->AddLine(ImVec2(std::round(x),std::round(centerY-9*s)),ImVec2(std::round(x),std::round(centerY+9*s)),ui::col(t.borderStrong));
    x+=std::round(6*s);
    {
        const float w=compact?h:labelW("New folder",true);
        ImGui::BeginDisabled(!canCreate);
        place(w);
        if(ui::button(compact?"##ToolbarNewFolder":"New folder##ToolbarNewFolder",ui::Icon::Plus,ui::Appearance::Quiet,ImVec2(w,h),"New folder")) {
            m_contextPanel=&source; m_newFolderName[0]=0; m_showNewFolderPopup=true;
        }
        ImGui::EndDisabled();
    }
    place(h);
    if(ui::button("##FileActions",ui::Icon::More,ui::Appearance::Quiet,ImVec2(h,h),"More actions")) ImGui::OpenPopup("##FileActionsMenu");
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(6*s, 6*s));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8*s, 4*s));
    if(ImGui::BeginPopup("##FileActionsMenu")) {
        if(ui::menuItem("Move to other pane",nullptr,false,canMove)) startWorkspaceTransfer(true);
        if(ui::menuItem("Rename...","F2",false,canRename)) {
            m_contextPanel=&source; m_contextIndex=*source.selectedIndices.begin(); strcpy_s(m_renameBuf,source.entryName(m_contextIndex).c_str());m_showRenamePopup=true;
        }
        if(ui::menuItemDanger("Delete...","Del",canDelete)) {
            m_contextPanel=&source;m_contextIndex=*source.selectedIndices.begin();m_deletePermanent=false;m_showDeleteConfirm=true;
        }
        if(ui::menuItem("New folder...",nullptr,false,canCreate)) {
            m_contextPanel=&source;m_newFolderName[0]=0;m_showNewFolderPopup=true;
        }
        ImGui::Separator();
        if(ui::menuItem("Show hidden files",nullptr,source.showHidden)) { source.showHidden=!source.showHidden;source.needsRefresh=true; }
        if(ui::menuItem("Selection details",nullptr,false,hasSelection)) m_workspaceDrawer=1;
        ImGui::Separator();
        if(ui::menuItem("All commands","Ctrl+K")) m_showCommandPalette=true;
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar(2);
    ImGui::BeginDisabled(!fileView||destination.isApps||destination.isConnections);
    ImGui::SetCursorScreenPos(ImVec2(std::round(std::max(x+8*s,origin.x+width-pad-compareW)),y));
    if(ui::button("Compare",ui::Icon::Compare,m_compareEnabled?ui::Appearance::Selected:ui::Appearance::Secondary,ImVec2(compareW,h),"Compare the two panes")) {
        m_compareEnabled=!m_compareEnabled;m_compareDirty=true;
    }
    ImGui::EndDisabled();
    ImGui::EndChild();
}

void App::renderPaneHeader(FilePanel& panel, PanelSide side) {
    (void)side;
    const float s=ui::scale();
    const ui::Tokens& t=ui::tok();
    ImGui::PushID(&panel);
    const bool phonePane=panel.isAndroid||panel.isApps||panel.isConnections;
    std::string title=panelDisplayName(panel);
    std::string status="Local storage";
    ImVec4 statusInk=t.muted;
    bool statusDot=false;
    if(panel.isConnections) status="USB and wireless";
    if(panel.isAndroid||panel.isApps) {
        const int slot=panel.deviceSlot;
        const bool online=panelAvailable(panel);
        status=online?"Connected":"Disconnected";
        statusInk=online?t.green:t.gold;
        statusDot=true;
        if (!panel.pendingDeviceSerial.empty()) { status=panel.deviceOpenError.empty()?"Opening files":"Unavailable"; statusInk=panel.deviceOpenError.empty()?t.accent:t.red; }
        if(online) {
            auto& client=deviceSession(slot).client;
            if(companion::isSerial(deviceSession(slot).serial)) status+=client.isDirectConnection()?" / Companion WiFi":" / Companion USB";
            else status+=client.isDirectConnection()?" / Direct":" / ADB";
            if(slot==0&&m_dualChannelAvailable) status+=" + "+m_secondaryChannelType;
        }
    }
    const bool showRoot=panel.isAndroid&&!panel.isApps&&!panel.isConnections&&panel.pendingDeviceSerial.empty();
    if (showRoot&&deviceSession(panel.deviceSlot).rootRequestPending) { status="Changing root access"; statusInk=t.accent; }

    const ImVec2 origin=ImGui::GetCursorScreenPos();
    const float width=ImGui::GetContentRegionAvail().x;
    const float height=std::round(42*s);
    const float centerY=std::round(origin.y+height*0.5f);
    ImDrawList* draw=ImGui::GetWindowDrawList();
    draw->AddLine(ImVec2(origin.x,origin.y+height-1),ImVec2(origin.x+width,origin.y+height-1),ui::col(t.divider));

    // Right side: info button and root toggle.
    const float iconBtn=ui::controlHeight();
    float right=origin.x+width-std::round(6*s);
    ImGui::SetCursorScreenPos(ImVec2(right-iconBtn,std::round(centerY-iconBtn*0.5f)));
    if(ui::button("##PaneInfo",ui::Icon::Info,ui::Appearance::Quiet,ImVec2(iconBtn,iconBtn),phonePane?"Device details":"Local file details")) {
        if(panel.isAndroid||panel.isApps){m_detailsDeviceSlot=panel.deviceSlot;m_workspaceDrawer=2;}
        else{m_lastFocusedPanel=&panel;m_workspaceDrawer=1;}
    }
    right-=iconBtn+std::round(4*s);
    if(showRoot) {
        auto& session=deviceSession(panel.deviceSlot);
        const char* rootLabel=session.rootRequestPending?"ROOT...":session.connected&&session.client.useRoot()?"ROOT ON":"ROOT";
        ImFont* mono=ui::monoMedium();
        const float rootW=std::round(ui::textSize(mono,mono->FontSize,rootLabel).x+12*s+5*s+16*s);
        right-=rootW;
        ImGui::SetCursorScreenPos(ImVec2(right,std::round(centerY-11*s)));
        renderDeviceRootButton(panel.deviceSlot,&panel);
        right-=std::round(8*s);
    }

    // Left side: device glyph, location menu button, status badge.
    float x=origin.x+std::round(12*s);
    const float glyph=std::round(15*s);
    ui::icon(phonePane?ui::Icon::Phone:ui::Icon::Computer,ImVec2(x,std::round(centerY-glyph*0.5f)),glyph,ui::col(t.text2));
    x+=glyph+std::round(6*s);
    ImFont* bold=ui::semibold();
    const ImVec2 badge=ui::badgeSize(status.c_str(),statusDot);
    const float chevron=std::round(13*s);
    const float available=std::max(0.0f,right-x);
    const bool showBadge=available>badge.x+120*s;
    const float titleRoom=std::max(30*s,available-(showBadge?badge.x+8*s:0)-chevron-14*s);
    const float titleW=std::min(titleRoom,ui::textSize(bold,bold->FontSize,title.c_str()).x);
    const float locationW=std::round(titleW+chevron+12*s);
    const float buttonH=std::round(26*s);
    ImGui::SetCursorScreenPos(ImVec2(x-4*s,std::round(centerY-buttonH*0.5f)));
    if(ImGui::InvisibleButton("##PaneLocation",ImVec2(locationW,buttonH))) ImGui::OpenPopup("##PaneLocationMenu");
    const bool locationHovered=ImGui::IsItemHovered();
    if(locationHovered) {
        ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        draw->AddRectFilled(ImGui::GetItemRectMin(),ImGui::GetItemRectMax(),ui::col(t.hover),4*s);
    }
    ui::tooltip("Choose a location");
    ui::drawTextCentered(ImVec2(x,0),centerY,title,titleW+1,ui::col(t.text),bold);
    ui::icon(ui::Icon::Down,ImVec2(std::round(x+titleW+4*s),std::round(centerY-chevron*0.5f)),chevron,ui::col(t.dim));
    x+=locationW+std::round(4*s);
    if(showBadge) {
        const ImVec4 fill=statusDot?ui::alpha(statusInk,0.12f):(t.light?ui::alpha(t.text,0.06f):ui::hex(0x22201D));
        ui::drawBadge(ImVec2(x,std::round(centerY-badge.y*0.5f)),status.c_str(),statusInk,fill,statusDot);
    }

    ImGui::SetNextWindowSizeConstraints(ImVec2(260*s,0),ImVec2(460*s,500*s));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(5*s, 5*s));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(8*s, 2*s));
    if(ImGui::BeginPopup("##PaneLocationMenu", ImGuiWindowFlags_NoScrollbar)) {
        {
            const ImVec2 cp=ImGui::GetCursorScreenPos();
            ui::drawCaption(ImVec2(cp.x+10*s,cp.y+5*s),"Location",ui::col(t.dim));
            ImGui::Dummy(ImVec2(1,ui::caption()->FontSize+10*s));
        }
        // Same Console rows as every other menu: check on the current location, state on the right in mono.
        if(!panel.isApps&&ui::menuItem("This PC",nullptr,!panel.isAndroid&&!panel.isConnections)) switchPanelMode(panel,false);
        for(int slot=0;slot < deviceSessionCount();++slot) {
            if(deviceSession(slot).serial.empty()&&!deviceSession(slot).connected) continue;
            std::string serial=deviceSession(slot).serial;
            std::string suffix=serial.size()>6?serial.substr(serial.size()-6):serial;
            const char* state=!deviceSession(slot).connected?(deviceForSlot(slot).isConnecting()?"preparing":"offline"):suffix.c_str();
            std::string label=deviceDisplayName(slot)+"##loc"+std::to_string(slot);
            if(ui::menuItem(label.c_str(),state,(panel.isAndroid||panel.isApps)&&panel.deviceSlot==slot)) {
                panel.pendingDeviceSerial.clear();panel.pendingDeviceName.clear();panel.deviceOpenError.clear();
                if(panel.isApps) {
                    panel.deviceSlot=slot;panel.appEntries.clear();panel.selectedIndices.clear();panel.needsRefresh=true;
                } else {
                    openDeviceSession(panel, slot);
                }
            }
        }
        ui::menuSeparator();
        if(ui::menuItem("Connect a device...")) switchWorkspace(Workspace::Devices);
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar(2);
    ImGui::SetCursorScreenPos(ImVec2(origin.x,origin.y+height));
    ImGui::Dummy(ImVec2(width,0));
    ImGui::PopID();
}

void App::renderPaneNavigation(FilePanel& panel) {
    const float s=ui::scale();
    const ui::Tokens& t=ui::tok();
    const float h=ui::controlHeight();
    const float rowH=h+std::round(12*s);
    bool requestEdit=m_lastFocusedPanel==&panel && ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_L);
    if(requestEdit){panel.editingPath=true;panel.pathFocusRequested=true;strcpy_s(panel.pathInput,panel.currentPath.c_str());}
    const ImVec2 origin=ImGui::GetCursorScreenPos();
    const float width=ImGui::GetContentRegionAvail().x;
    const float y=std::round(origin.y+(rowH-h)*0.5f);
    float x=origin.x+std::round(6*s);
    auto history=[&](int step) {
        panel.navHistoryPos += step;
        const std::string path = panel.navHistory[panel.navHistoryPos];
        navigateToDirectory(panel, path);
        strcpy_s(panel.pathInput, panel.currentPath.c_str());
    };
    auto navButton=[&](const char* id,ui::Icon icon,bool enabled,const char* hint){
        ImGui::SetCursorScreenPos(ImVec2(x,y));
        ImGui::BeginDisabled(!enabled);
        const bool pressed=ui::button(id,icon,ui::Appearance::Quiet,ImVec2(h,h),hint);
        ImGui::EndDisabled();
        x+=h;
        return pressed&&enabled;
    };
    if(navButton("##Back",ui::Icon::Back,panel.navHistoryPos>0,"Back")) history(-1);
    if(navButton("##Forward",ui::Icon::Forward,panel.navHistoryPos>=0&&panel.navHistoryPos+1<(int)panel.navHistory.size(),"Forward")) history(1);
    if(navButton("##Up",ui::Icon::Up,true,"Up one folder")) navigateUp(panel);
    x+=std::round(4*s);
    const float refreshX=origin.x+width-std::round(6*s)-h;
    const float fieldRight=refreshX-std::round(4*s);
    const ImVec2 fieldMin(std::round(x),y), fieldMax(std::round(std::max(x+40*s,fieldRight)),y+h);
    ImDrawList* draw=ImGui::GetWindowDrawList();
    ImFont* mono=ui::mono();
    if(panel.editingPath) {
        ImGui::SetCursorScreenPos(fieldMin);
        ImGui::SetNextItemWidth(fieldMax.x-fieldMin.x);
        if(requestEdit || panel.pathFocusRequested){ImGui::SetKeyboardFocusHere();panel.pathFocusRequested=false;}
        ImGui::PushFont(mono);
        ImGui::PushStyleVar(ImGuiStyleVar_FramePadding,ImVec2(9*s,std::round((h-mono->FontSize)*0.5f)));
        ImGui::PushStyleColor(ImGuiCol_Border,ui::alpha(t.accent,0.7f));
        if(ImGui::InputText("##FolderPath",panel.pathInput,sizeof(panel.pathInput),ImGuiInputTextFlags_EnterReturnsTrue|ImGuiInputTextFlags_AutoSelectAll)) {
            std::string path=panel.pathInput;
            if(!path.empty()){navigateToDirectory(panel,path);panel.editingPath=false;}
        }
        ImGui::PopStyleColor();
        ImGui::PopStyleVar();
        ImGui::PopFont();
        if(ImGui::IsKeyPressed(ImGuiKey_Escape))panel.editingPath=false;
    } else {
        draw->AddRectFilled(fieldMin,fieldMax,ui::col(t.field),4*s);
        draw->AddRect(fieldMin,fieldMax,ui::col(t.borderStrong),4*s);
        // Path as mono text; each segment navigates to that folder.
        struct Crumb { std::string label, path; };
        std::vector<Crumb> crumbs;
        std::string path=panel.currentPath;
        const char separator=panel.isAndroid?'/':'\\';
        const std::string sepText(1,separator);
        size_t offset=0;
        if(panel.isAndroid&&path.starts_with('/')){crumbs.push_back({"/","/"});offset=1;}
        else if(path.size()>=2&&path[1]==':'){crumbs.push_back({path.substr(0,2)+"\\",path.substr(0,2)+"\\"});offset=std::min<size_t>(3,path.size());}
        while(offset<path.size()){
            size_t next=path.find(separator,offset);if(next==std::string::npos)next=path.size();
            if(next>offset)crumbs.push_back({path.substr(offset,next-offset),path.substr(0,next)});
            offset=next+1;
        }
        const float editW=std::round(h-6*s);
        const float textLeft=fieldMin.x+std::round(9*s);
        const float textRight=fieldMax.x-editW-std::round(6*s);
        const float sepW=ui::textSize(mono,mono->FontSize,sepText.c_str()).x;
        auto crumbW=[&](size_t i){return ui::textSize(mono,mono->FontSize,crumbs[i].label.c_str()).x;};
        // Keep as many trailing segments as fit; earlier ones collapse into "...".
        size_t first=0;
        float total=0;
        for(size_t i=0;i<crumbs.size();++i){
            total+=crumbW(i);
            if(i>0&&!(i==1&&(crumbs[0].label=="/"||crumbs[0].label.back()=='\\')))total+=sepW;
        }
        const float ellipsisW=ui::textSize(mono,mono->FontSize,"...").x+sepW;
        while(first+1<crumbs.size()&&total+(first>0?ellipsisW:0)>textRight-textLeft) {
            total-=crumbW(first)+sepW;
            ++first;
        }
        float cx=textLeft;
        const float cy=std::round(y+(h-mono->FontSize)*0.5f);
        ImGui::PushClipRect(fieldMin,ImVec2(textRight,fieldMax.y),true);
        if(first>0) {
            ImGui::SetCursorScreenPos(ImVec2(cx,y));
            const float w=ui::textSize(mono,mono->FontSize,"...").x;
            if(ImGui::InvisibleButton("##ParentFolders",ImVec2(w,h))) ImGui::OpenPopup("##ParentFolderMenu");
            const bool hovered=ImGui::IsItemHovered();
            if(hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            ui::tooltip("Parent folders");
            draw->AddText(mono,mono->FontSize,ImVec2(cx,cy),ui::col(hovered?t.text:t.muted),"...");
            cx+=w;
            draw->AddText(mono,mono->FontSize,ImVec2(cx,cy),ui::col(t.dim),sepText.c_str());
            cx+=sepW;
        }
        for(size_t i=first;i<crumbs.size();++i) {
            if(i>first&&!(i==1&&(crumbs[0].label=="/"||crumbs[0].label.back()=='\\'))) {
                draw->AddText(mono,mono->FontSize,ImVec2(cx,cy),ui::col(t.dim),sepText.c_str());
                cx+=sepW;
            }
            const float w=std::min(crumbW(i),std::max(8*s,textRight-cx));
            ImGui::PushID((int)i);
            ImGui::SetCursorScreenPos(ImVec2(cx,y));
            const bool clicked=ImGui::InvisibleButton("##Crumb",ImVec2(std::max(1.0f,w),h));
            const bool hovered=ImGui::IsItemHovered();
            if(hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            ui::tooltip(crumbs[i].path.c_str());
            ImGui::PopID();
            const bool last=i+1==crumbs.size();
            ui::drawTextClipped(ImVec2(cx,cy),crumbs[i].label,w+1,ui::col(hovered?t.accent:last?t.text:t.text2),mono->FontSize,mono);
            if(clicked) navigateToDirectory(panel,crumbs[i].path);
            cx+=w;
        }
        ImGui::PopClipRect();
        if(ImGui::BeginPopup("##ParentFolderMenu")) {
            for(auto& crumb:crumbs)if(ui::menuItem(crumb.path.c_str()))navigateToDirectory(panel,crumb.path);
            ImGui::EndPopup();
        }
        // Empty part of the field starts editing, like a path bar.
        if(cx<textRight-4*s) {
            ImGui::SetCursorScreenPos(ImVec2(cx+2*s,y));
            if(ImGui::InvisibleButton("##PathBlank",ImVec2(textRight-cx-2*s,h))){panel.editingPath=true;panel.pathFocusRequested=true;strcpy_s(panel.pathInput,panel.currentPath.c_str());}
            if(ImGui::IsItemHovered())ImGui::SetMouseCursor(ImGuiMouseCursor_TextInput);
        }
        ImGui::SetCursorScreenPos(ImVec2(fieldMax.x-editW-std::round(3*s),std::round(y+3*s)));
        if(ui::button("##EditPath",ui::Icon::Pencil,ui::Appearance::Quiet,ImVec2(editW,editW),"Edit folder path (Ctrl+L)")){panel.editingPath=true;panel.pathFocusRequested=true;strcpy_s(panel.pathInput,panel.currentPath.c_str());}
    }
    ImGui::SetCursorScreenPos(ImVec2(refreshX,y));
    if(ui::button("##RefreshFolder",ui::Icon::Refresh,ui::Appearance::Quiet,ImVec2(h,h),"Refresh folder (F5)"))panel.needsRefresh=true;
    ImGui::SetCursorScreenPos(ImVec2(origin.x,origin.y+rowH));
    ImGui::Dummy(ImVec2(width,0));
}

namespace {
int activeChannelCount(const TransferBatch& batch) {
    int channels = 0;
    for (int i = 0; i < TransferBatch::MAX_CHANNELS; ++i) {
        const auto& channel = batch.channels[i];
        if (channel.bytesTransferred.load() || channel.totalBytes.load() || channel.speed.load() > 0) ++channels;
    }
    return channels;
}

float dockRowHeight() { return std::round(std::max(26 * ui::scale(), ImGui::GetTextLineHeight() + 10 * ui::scale())); }
}

float App::transferDockHeight() {
    const float s = ui::scale();
    std::lock_guard<std::mutex> lock(m_batchMutex);
    if (m_batchQueue.empty() || m_transferDockCollapsed) return 0;
    const auto batch = visibleTransfer(m_batchQueue);
    int upcoming = 0;
    for (const auto& candidate : m_batchQueue)
        if (candidate != batch && !finished(candidate->state.load())) ++upcoming;
    const float row = dockRowHeight();
    float height = 12*s + ui::controlHeight() + 8*s;          // header
    height += row + 14*s;                                      // now row + progress bar
    height += row;                                             // detail line
    if (upcoming > 0) height += 6*s + row * (1 + std::min(upcoming, 3));
    if (m_showTransferChannels) height += 6*s + row * std::max(1, activeChannelCount(*batch));
    return height + 10*s;
}

void App::renderTransferDock(float height) {
    if (height <= 0) return;
    const float s = ui::scale();
    std::vector<std::shared_ptr<TransferBatch>> batches;
    { std::lock_guard<std::mutex> lock(m_batchMutex); batches.assign(m_batchQueue.begin(),m_batchQueue.end()); }
    if (batches.empty()) return;
    auto batch = visibleTransfer(batches);
    std::vector<std::shared_ptr<TransferBatch>> upcoming;
    int finishedCount = 0;
    for (auto& candidate : batches) {
        if (candidate == batch) continue;
        if (finished(candidate->state.load())) ++finishedCount;
        else upcoming.push_back(candidate);
    }

    const auto state = batch->state.load();
    const bool done = finished(state);
    const bool preparing = state == BatchState::Preparing;
    const bool waiting = batch->waitingConflict && !done;
    const bool disconnected = batch->disconnected && !done;
    const bool cancelling = batch->stopRequested && !done;
    const bool paused = !done && (state == BatchState::Paused || batch->pauseRequested);
    const bool running = state == BatchState::Running && !disconnected && !paused && !cancelling;
    const bool completed = state == BatchState::Completed;
    const bool errors = state == BatchState::Failed || (completed && (batch->errorSkippedFiles > 0 || batch->crcFailCount() > 0));
    const int count = preparing ? 0 : batch->totalFiles();
    const uint64_t transferred = batch->totalTransferred.load();
    const uint64_t total = batch->totalBytes.load();
    const std::string source = batch->isLocalCopy || (!batch->isPull && !batch->isCrossDevice) ? "This PC" : deviceDisplayName(batch->srcDeviceSlot);
    const std::string destination = batch->isLocalCopy || (batch->isPull && !batch->isCrossDevice) ? "This PC" : deviceDisplayName(batch->dstDeviceSlot);

    ui::PanelStyle theme(m_resolvedLightTheme);
    const std::string status = cancelling ? "Cancelling" : waiting ? "Needs a decision" : disconnected ? "Waiting for phone" :
        errors ? (completed ? "Finished with errors" : "Failed") : completed ? "Completed" :
        paused ? "Paused" : state == BatchState::Stopped ? "Cancelled" :
        preparing ? "Scanning" : state == BatchState::Queued ? "Queued" :
        state == BatchState::Verifying ? "Verifying" : batch->isMove ? "Moving" : "Copying";
    const ImVec4 tone = errors ? theme.red : waiting || disconnected || paused ? theme.gold :
        completed ? theme.green : done || cancelling ? theme.muted : ImGui::GetStyleColorVec4(ImGuiCol_CheckMark);
    const std::string name = preparing ? std::to_string(batch->discoveredItems.load())+" items found" :
        count == 1 ? batch->files.front().displayName : std::to_string(count)+" items";

    std::string amount, rate, detail;
    if (!preparing && total > 0) amount = formatSize(transferred)+" of "+formatSize(total);
    if (running) {
        const double speed = batch->speedBytesPerSec.load();
        rate = speed > 0 ? formatSpeed(speed) : "Starting";
        const double eta = batch->etaSeconds.load();
        if (eta >= 0) rate += ", "+formatETA(eta)+" left";
    } else if (completed) {
        rate = formatSpeed(batch->finalAvgSpeed.load())+" average, "+formatETA(batch->finalTimeSec.load());
    }
    if (waiting) detail = "A file already exists at the destination.";
    else if (disconnected) detail = "Reconnect the phone or retry.";
    else if (errors) detail = std::to_string(batch->errorSkippedFiles + batch->crcFailCount())+" files failed. See details.";
    else if (completed) detail = batch->skippedFiles > 0 ? std::to_string(batch->skippedFiles)+" skipped" :
        !batch->crcResults.empty() ? "All files verified" : "All items transferred";
    else if (state == BatchState::Verifying) detail = "Comparing checksums";
    else if (count > 1) detail = std::to_string(std::min(batch->completedFiles(),count))+" of "+std::to_string(count)+" files done";
    else if (count == 1) detail = "To "+parentPath(batch->files.front().destPath);

    const float row = dockRowHeight();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(12*s,10*s));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding,0);
    ImGui::PushStyleColor(ImGuiCol_ChildBg,ui::tok().surface);
    ImGui::BeginChild("##TransferDock",ImVec2(ImGui::GetContentRegionAvail().x,height),ImGuiChildFlags_AlwaysUseWindowPadding,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar();
    ImDrawList* draw = ImGui::GetWindowDrawList();
    const ImVec2 winPos = ImGui::GetWindowPos();
    draw->AddLine(winPos,ImVec2(winPos.x+ImGui::GetWindowWidth(),winPos.y),ImGui::GetColorU32(ImGuiCol_Border));
    const float left = ImGui::GetCursorScreenPos().x;
    const float width = ImGui::GetContentRegionAvail().x;
    const float right = left + width;
    const ImU32 text = ImGui::GetColorU32(ImGuiCol_Text), muted = ImGui::GetColorU32(ImGuiCol_TextDisabled);

    // Header: title, route and actions.
    {
        const float top = ImGui::GetCursorScreenPos().y;
        const float h = ui::controlHeight();
        const float textY = std::round(top + (h - ImGui::GetFontSize()) * 0.5f);
        const float titleW = ui::drawCaption(ImVec2(left, std::round(top + (h - ui::caption()->FontSize) * 0.5f)), "Transfers", ui::col(ui::tok().text2), 0.08f);

        struct Action { const char* id; const char* label; ui::Icon icon; bool show; };
        const Action actions[] = {
            {"##DockReview","Review",ui::Icon::Info,waiting && !cancelling},
            {"##DockRetry","Retry",ui::Icon::Refresh,disconnected && !waiting && !cancelling},
            {"##DockPause",paused?"Resume":"Pause",paused?ui::Icon::Play:ui::Icon::Pause,
                !waiting && !disconnected && !cancelling && (state == BatchState::Running || state == BatchState::Paused)},
            {"##DockCancel","Cancel",ui::Icon::Close,!done && !cancelling},
            {"##DockChannels","Channels",ui::Icon::Transfer,true},
            {"##DockDetails","Details",ui::Icon::Log,true},
        };
        ImFont* buttonFont = ui::medium();
        auto actionWidth = [&](const char* label) { return std::round(buttonFont->CalcTextSizeA(buttonFont->FontSize, FLT_MAX, 0, label).x + 15*s + 7*s + 20*s); };
        float actionsW = h;  // collapse button
        for (const auto& action : actions)
            if (action.show) actionsW += actionWidth(action.label) + 4*s;
        float x = right - actionsW;
        {
            ImFont* mono = ui::mono();
            ui::drawTextClipped(ImVec2(left + titleW + 12*s, std::round(top + (h - mono->FontSize) * 0.5f)), source+"  ->  "+destination,
                std::max(0.0f, x - 12*s - (left + titleW + 12*s)), muted, mono->FontSize, mono);
        }
        (void)textY;
        for (const auto& action : actions) {
            if (!action.show) continue;
            const float w = actionWidth(action.label);
            ImGui::SetCursorScreenPos(ImVec2(std::round(x), top));
            const bool selected = action.id == std::string("##DockChannels") && m_showTransferChannels;
            std::string id = std::string(action.label) + action.id;
            if (ui::button(id.c_str(), action.icon, selected ? ui::Appearance::Selected : ui::Appearance::Secondary, ImVec2(w, h))) {
                const std::string which = action.id;
                if (which == "##DockReview") m_transferAttentionFocus = true;
                else if (which == "##DockRetry") {
                    batch->logEvent(LogLevel::Info,"Retry requested");
                    { std::lock_guard<std::mutex> lock(m_batchMutex); ++batch->retryGeneration; batch->userRetryRequested = true; }
                    m_batchCV.notify_all();
                } else if (which == "##DockPause") {
                    batch->logEvent(LogLevel::Info,paused ? "Resume requested" : "Pause requested");
                    { std::lock_guard<std::mutex> lock(m_batchMutex); batch->pauseRequested = !paused; }
                    m_batchCV.notify_all();
                } else if (which == "##DockCancel") {
                    m_cancelDockBatch = batch;
                    ImGui::OpenPopup("##CancelDockTransfer");
                } else if (which == "##DockChannels") m_showTransferChannels = !m_showTransferChannels;
                else { m_transferDetailsBatch = batch; m_overlayVisible = true; }
            }
            x += w + 4*s;
        }
        ImGui::SetCursorScreenPos(ImVec2(std::round(x), top));
        if (ui::button("##DockCollapse", ui::Icon::Down, ui::Appearance::Quiet, ImVec2(h, h), "Hide panel")) m_transferDockCollapsed = true;
        ImGui::SetCursorScreenPos(ImVec2(left, top + h + 8*s));
    }

    // Now: status, name, amount and progress.
    {
        const float top = ImGui::GetCursorScreenPos().y;
        const float textY = std::round(top + (row - ImGui::GetTextLineHeight()) * 0.5f);
        draw->AddCircleFilled(ImVec2(left + 3.5f*s, std::round(top + row * 0.5f)), 3.5f*s, ImGui::GetColorU32(tone), 12);
        const float statusW = ImGui::CalcTextSize(status.c_str()).x;
        draw->AddText(ImVec2(left + 14*s, textY), ImGui::GetColorU32(tone), status.c_str());
        std::string trailing = amount;
        if (!rate.empty()) trailing += trailing.empty() ? rate : "    " + rate;
        ImFont* mono = ui::mono();
        const float trailingW = ui::textSize(mono, mono->FontSize, trailing.c_str()).x;
        draw->AddText(mono, mono->FontSize, ImVec2(std::round(right - trailingW), std::round(top + (row - mono->FontSize) * 0.5f)), muted, trailing.c_str());
        const float nameX = left + 14*s + statusW + 12*s;
        ui::drawTextClipped(ImVec2(nameX, textY), name, std::max(0.0f, right - trailingW - 16*s - nameX), text);

        const float barY = top + row + 4*s;
        const float progress = completed ? 1.0f : state == BatchState::Verifying ? batch->crcProgress.load() : batch->totalProgress.load();
        draw->AddRectFilled(ImVec2(left, barY), ImVec2(right, barY + 6*s), ui::col(ui::tok().border), 1*s);
        if (preparing || cancelling || state == BatchState::Queued) {
            const float t = std::fmod((float)ImGui::GetTime() * 0.6f, 1.0f);
            const float segment = width * 0.25f;
            const float a = left + (width + segment) * t - segment;
            draw->AddRectFilled(ImVec2(std::max(left, a), barY), ImVec2(std::min(right, a + segment), barY + 6*s), ImGui::GetColorU32(tone), 1*s);
        } else if (progress > 0) {
            draw->AddRectFilled(ImVec2(left, barY), ImVec2(std::round(left + width * std::clamp(progress, 0.0f, 1.0f)), barY + 6*s), ImGui::GetColorU32(tone), 1*s);
        }
        ImGui::SetCursorScreenPos(ImVec2(left, top + row + 14*s));
    }

    // Detail line with the finished summary on the right.
    {
        const float top = ImGui::GetCursorScreenPos().y;
        const float textY = std::round(top + (row - ImGui::GetTextLineHeight()) * 0.5f);
        float detailRight = right;
        if (finishedCount > 0) {
            const std::string label = std::to_string(finishedCount) + " finished";
            const float w = ImGui::CalcTextSize(label.c_str()).x;
            ImGui::SetCursorScreenPos(ImVec2(right - w, textY));
            ImGui::InvisibleButton("##DockFinished", ImVec2(w, ImGui::GetTextLineHeight()));
            const bool hovered = ImGui::IsItemHovered();
            if (hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            if (ImGui::IsItemClicked()) { m_transferDetailsBatch.reset(); m_overlayVisible = true; }
            draw->AddText(ImVec2(right - w, textY), hovered ? text : muted, label.c_str());
            detailRight = right - w - 16*s;
        }
        ui::drawTextClipped(ImVec2(left + 16*s, textY), detail, std::max(0.0f, detailRight - left - 16*s),
            errors || waiting ? ImGui::GetColorU32(tone) : muted);
        ImGui::SetCursorScreenPos(ImVec2(left, top + row));
    }

    // Up next: numbered queue.
    if (!upcoming.empty()) {
        float top = ImGui::GetCursorScreenPos().y + 6*s;
        draw->AddLine(ImVec2(left, top - 3*s), ImVec2(right, top - 3*s), ImGui::GetColorU32(ImGuiCol_Border));
        const std::string heading = "Up next (" + std::to_string(upcoming.size()) + ")";
        draw->AddText(ImVec2(left, std::round(top + (row - ImGui::GetTextLineHeight()) * 0.5f)), muted, heading.c_str());
        top += row;
        for (int i = 0; i < (int)std::min<size_t>(upcoming.size(), 3); ++i) {
            const auto& next = upcoming[i];
            ImGui::PushID(next.get());
            ImGui::SetCursorScreenPos(ImVec2(left, top));
            const bool clicked = ImGui::InvisibleButton("##Next", ImVec2(width, row));
            const bool hovered = ImGui::IsItemHovered();
            ImGui::PopID();
            if (hovered) draw->AddRectFilled(ImVec2(left - 6*s, top), ImVec2(right + 6*s, top + row), ImGui::GetColorU32(ImGuiCol_ButtonHovered), 4*s);
            if (clicked) { m_transferDetailsBatch = next; m_overlayVisible = true; }
            const float textY = std::round(top + (row - ImGui::GetTextLineHeight()) * 0.5f);
            const std::string index = std::to_string(i + 1);
            draw->AddText(ImVec2(left + 4*s, textY), muted, index.c_str());
            const std::string src = next->isLocalCopy || (!next->isPull && !next->isCrossDevice) ? "This PC" : deviceDisplayName(next->srcDeviceSlot);
            const std::string dst = next->isLocalCopy || (next->isPull && !next->isCrossDevice) ? "This PC" : deviceDisplayName(next->dstDeviceSlot);
            const bool scanning = next->state.load() == BatchState::Preparing;
            const std::string what = scanning ? "Scanning" : std::to_string(next->totalFiles()) + (next->totalFiles() == 1 ? " item" : " items");
            const std::string size = scanning ? "" : formatSize(next->totalBytes.load());
            const float sizeW = ImGui::CalcTextSize(size.c_str()).x;
            draw->AddText(ImVec2(right - sizeW, textY), muted, size.c_str());
            ui::drawTextClipped(ImVec2(left + 24*s, textY), what + "    " + src + "  >  " + dst,
                std::max(0.0f, right - sizeW - 16*s - left - 24*s), text);
            top += row;
        }
        ImGui::SetCursorScreenPos(ImVec2(left, top));
    }

    // Channels
    if (m_showTransferChannels) {
        float top = ImGui::GetCursorScreenPos().y + 6*s;
        draw->AddLine(ImVec2(left, top - 3*s), ImVec2(right, top - 3*s), ImGui::GetColorU32(ImGuiCol_Border));
        bool any = false;
        for (int i = 0; i < TransferBatch::MAX_CHANNELS; ++i) {
            const auto& channel = batch->channels[i];
            const auto bytes = channel.bytesTransferred.load();
            const auto assigned = channel.totalBytes.load();
            const double speed = running ? channel.speed.load() : 0;
            if (bytes == 0 && assigned == 0 && speed == 0) continue;
            any = true;
            const float textY = std::round(top + (row - ImGui::GetTextLineHeight()) * 0.5f);
            const std::string label = "Channel " + std::to_string(i + 1);
            draw->AddText(ImVec2(left, textY), muted, label.c_str());
            const float barX = left + 110*s, barW = std::max(40*s, width * 0.35f);
            const float fraction = assigned ? (float)((double)bytes / (double)assigned) : 0.0f;
            draw->AddRectFilled(ImVec2(barX, top + row * 0.5f - 2*s), ImVec2(barX + barW, top + row * 0.5f + 2*s), ImGui::GetColorU32(ImGuiCol_FrameBgHovered), 2*s);
            draw->AddRectFilled(ImVec2(barX, top + row * 0.5f - 2*s), ImVec2(barX + barW * std::clamp(fraction, 0.0f, 1.0f), top + row * 0.5f + 2*s), ImGui::GetColorU32(tone), 2*s);
            const std::string value = formatSpeed(speed) + "    " + formatSize(bytes);
            draw->AddText(ImVec2(barX + barW + 16*s, textY), text, value.c_str());
            top += row;
        }
        if (!any) {
            draw->AddText(ImVec2(left, std::round(top + (row - ImGui::GetTextLineHeight()) * 0.5f)), muted, done ? "No active channels" : "Waiting for data");
            top += row;
        }
        ImGui::SetCursorScreenPos(ImVec2(left, top));
    }

    if (ImGui::BeginPopup("##CancelDockTransfer")) {
        auto pendingCancel = m_cancelDockBatch.lock();
        if (!pendingCancel || finished(pendingCancel->state.load())) {
            ImGui::CloseCurrentPopup();
        } else {
            ImGui::TextUnformatted("Cancel this transfer?");
            ImGui::Spacing();
            if (ui::button("Keep going",ui::Icon::Play,ui::Appearance::Secondary)) ImGui::CloseCurrentPopup();
            ImGui::SameLine(0,6*s);
            if (ui::button("Cancel transfer",ui::Icon::Close,ui::Appearance::Primary)) {
                pendingCancel->logEvent(LogLevel::Info,"Cancel requested");
                {
                    std::lock_guard<std::mutex> lock(m_batchMutex);
                    pendingCancel->requestStop();
                    pendingCancel->userRetryRequested = false;
                }
                m_batchCV.notify_all();
                ImGui::CloseCurrentPopup();
            }
        }
        ImGui::EndPopup();
    }
    ImGui::EndChild();
    ImGui::PopStyleVar();
}

void App::renderWorkspaceDrawer(float width, float height) {
    if(!m_workspaceDrawer)return;
    const float s=ui::scale();
    const float h=ui::controlHeight();
    ui::PanelStyle theme(m_resolvedLightTheme);
    const ui::Tokens& t=ui::tok();
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(14*s,12*s));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding,0);
    ImGui::PushStyleColor(ImGuiCol_ChildBg,t.surface);
    ImGui::BeginChild("##Inspector",ImVec2(width,height),ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
    ImDrawList* draw=ImGui::GetWindowDrawList();
    {
        const ImVec2 wp=ImGui::GetWindowPos();
        draw->AddLine(ImVec2(wp.x,wp.y),ImVec2(wp.x,wp.y+height),theme.color(t.border));
    }
    const float inner=ImGui::GetContentRegionAvail().x;
    const float line=ImGui::GetFontSize();
    // Header
    {
        const ImVec2 p=ImGui::GetCursorScreenPos();
        const char* title=m_workspaceDrawer==1?"Details":"Device";
        ui::drawCaption(ImVec2(p.x,std::round(p.y+(h-ui::caption()->FontSize)*0.5f)),title,theme.color(t.text2),0.08f);
        ImGui::SetCursorScreenPos(ImVec2(p.x+inner-h,p.y));
        if(ui::button("##CloseDrawer",ui::Icon::Close,ui::Appearance::Quiet,ImVec2(h,h),"Close (Esc)"))m_workspaceDrawer=0;
        ImGui::SetCursorScreenPos(ImVec2(p.x,p.y+h+12*s));
        draw->AddLine(ImVec2(p.x-14*s,std::round(p.y+h+6*s)),ImVec2(p.x+inner+14*s,std::round(p.y+h+6*s)),theme.color(t.border));
    }
    // Label above value, value clipped to one line with a tooltip.
    auto field=[&](const char* label,const std::string& value) {
        const ImVec2 p=ImGui::GetCursorScreenPos();
        ui::drawCaption(p,label,theme.color(t.dim));
        ImFont* mono=ui::mono();
        const float valueY=std::round(p.y+ui::caption()->FontSize+5*s);
        ui::drawTextClipped(ImVec2(p.x,valueY),value.empty()?std::string("-"):value,inner,theme.color(t.text),mono->FontSize,mono);
        ImGui::Dummy(ImVec2(inner,ui::caption()->FontSize+5*s+mono->FontSize+2*s));
        if(ImGui::IsItemHovered()&&mono->CalcTextSizeA(mono->FontSize,FLT_MAX,0,value.c_str()).x>inner)ImGui::SetTooltip("%s",value.c_str());
        ImGui::Dummy(ImVec2(1,8*s));
    };
    auto action=[&](const char* label,ui::Icon icon,ui::Appearance look=ui::Appearance::Secondary,const char* hint=nullptr) {
        const bool pressed=ui::button(label,icon,look,ImVec2(inner,h),hint);
        ImGui::Dummy(ImVec2(1,2*s));
        return pressed;
    };
    auto group=[&](const char* title) {
        ImGui::Dummy(ImVec2(1,8*s));
        const ImVec2 p=ImGui::GetCursorScreenPos();
        draw->AddLine(ImVec2(p.x-14*s,p.y),ImVec2(p.x+inner+14*s,p.y),theme.color(t.divider));
        ui::drawCaption(ImVec2(p.x,p.y+10*s),title,theme.color(t.dim));
        ImGui::Dummy(ImVec2(inner,ui::caption()->FontSize+18*s));
    };

    if(m_workspaceDrawer==2) {
        int slot=m_detailsDeviceSlot;
        ImGui::SetNextItemWidth(inner);
        if(ui::beginCombo("##DetailsDevice",deviceDisplayName(slot).c_str())) {
            for(int i=0;i < deviceSessionCount();++i)if(!deviceSession(i).serial.empty()) {
                if(ImGui::Selectable((deviceDisplayName(i)+"##"+std::to_string(i)).c_str(),i==slot))m_detailsDeviceSlot=i;
            }
            ImGui::EndCombo();
        }
        ImGui::Dummy(ImVec2(1,8*s));
        const bool connected=deviceSession(slot).connected&&deviceSession(slot).client.isServerRunning();
        const std::string& serial=deviceSession(slot).serial;
        std::string route=companion::isSerial(serial)?(deviceSession(slot).client.isDirectConnection()?"Companion app, WiFi":"Companion app, USB")
            :(deviceSession(slot).client.isDirectConnection()?"Direct TCP":"ADB");
        if(slot==0&&m_dualChannelAvailable)route+=" + "+m_secondaryChannelType;
        field("Status",connected?"Connected":"Disconnected");
        field("Connection",route);
        field("Serial",serial);
        {
            std::string appId=companion::isSerial(serial)?companion::idFromSerial(serial):companion::deviceForAdb(deviceIdentity(serial));
            if(!appId.empty()&&!companion::linkedAdb(appId).empty()) {
                group("Connect with");
                renderConnectionModeSwitch(appId,ImGui::GetCursorScreenPos(),ImVec2(inner,h));
                ImGui::Dummy(ImVec2(inner,h+8*s));
            }
        }
        group("Root");
        renderDeviceRootButton(slot);
        group("Transfer channels");
        auto& prefs=m_prefs.pipePreferencesFor(serial);
        auto channelRow=[&](const char* label,const char* id,int& value) {
            const ImVec2 p=ImGui::GetCursorScreenPos();
            draw->AddText(ImVec2(p.x,std::round(p.y+(h-line)*0.5f)),theme.color(t.text2),label);
            const float item=std::round((inner*0.6f-12*s)/4);
            for(int n=1;n<=4;++n) {
                ImGui::SetCursorScreenPos(ImVec2(p.x+inner-(5-n)*(item+4*s)+4*s,p.y));
                const std::string text=std::to_string(n)+"##"+id+std::to_string(n);
                if(ui::button(text.c_str(),ui::Icon::None,value==n?ui::Appearance::Selected:ui::Appearance::Secondary,ImVec2(item,h))&&value!=n){value=n;m_prefs.save();}
            }
            ImGui::SetCursorScreenPos(ImVec2(p.x,p.y+h+6*s));
        };
        channelRow("USB","usbStreams",prefs.usbPipeCount);
        channelRow("WiFi","wifiStreams",prefs.wifiPipeCount);
        ImGui::Dummy(ImVec2(1,4*s));
        if(action("Network adapters",ui::Icon::Wifi))m_showNicConfig=true;
        if(action("Root, keep awake and ADB",ui::Icon::Settings))m_showDeviceSettings=true;
        group("Windows drive");
        auto& mount=DeviceMountManager::instance(slot);
        ImGui::BeginDisabled(!connected||m_asyncBusy||deviceSession(slot).rootRequestPending);
        if(mount.isMounted()) {
            if(action(("Open drive "+mount.mountPoint()).c_str(),ui::Icon::Drive)) {
                auto path=workspaceWide(mount.mountPoint());ShellExecuteW(nullptr,L"explore",path.c_str(),nullptr,nullptr,SW_SHOWNORMAL);
            }
            if(action("Unmount",ui::Icon::Close))postAsync("Unmounting drive...",[slot](){DeviceMountManager::instance(slot).unmount();});
        } else if(action("Mount as drive",ui::Icon::Drive)) {
            std::string root=deviceSession(slot).storageRoot,drive=DeviceMountManager::availableMountPoint();
            postAsync("Mounting drive...",[this,slot,root,drive](){
                bool ok=DeviceMountManager::instance(slot).mount(&deviceSession(slot).client,root,drive);
                m_statusMessage=ok?"Mounted as "+drive:"Unable to mount the drive. Check the Dokan installation.";
                m_statusTime=std::chrono::steady_clock::now();
            });
        }
        ImGui::EndDisabled();
        group("WiFi");
        if(action("Pair over WiFi",ui::Icon::Qr))openWifiPairing();
        ImGui::BeginDisabled(!connected);
        if(action("Switch to WiFi",ui::Icon::Wifi)){if(!m_wizardBusy)m_wizardSerial=serial;openWifiWizard();}
        ImGui::EndDisabled();
    } else {
        FilePanel* panel=m_lastFocusedPanel?m_lastFocusedPanel:&m_rightPanel;
        if(panel->selectedIndices.empty()) {
            field("Location",panelDisplayName(*panel));
            field("Folder",panel->currentPath);
            field("Items",std::to_string(panel->entryCount()));
            ImGui::TextDisabled("No selection");
        } else if(panel->selectedIndices.size()>1) {
            field("Selection",std::to_string(panel->selectedIndices.size())+" items");
            field("Total size",formatSize(panel->selectedFileSize()));
            field("Folder",panel->currentPath);
        } else {
            int index=*panel->selectedIndices.begin();
            if(panel->validIndex(index)) {
                const std::string name=panel->entryName(index);
                const bool dir=panel->entryIsDir(index);
                auto dot=name.find_last_of('.');
                std::string type=dir?"Folder":(dot!=std::string::npos&&dot>0?name.substr(dot+1)+" file":"File");
                if(!dir&&dot!=std::string::npos)std::transform(type.begin(),type.begin()+(type.size()-5),type.begin(),[](unsigned char c){return (char)std::toupper(c);});
                // Icon tile with the name
                {
                    const ImVec2 p=ImGui::GetCursorScreenPos();
                    const float tile=std::round(36*s);
                    theme.tile(dir?ui::Icon::Folder:ui::Icon::File,p,tile/theme.s,dir?t.accent:t.muted);
                    ui::drawTextClipped(ImVec2(p.x+tile+12*s,std::round(p.y+(tile-line)*0.5f)),name,inner-tile-12*s,theme.color(theme.text));
                    ImGui::Dummy(ImVec2(inner,tile+12*s));
                }
                field("Type",type);
                if(!dir)field("Size",formatSize(panel->entrySize(index)));
                field("Modified",panel->entryDate(index));
                std::string full=panel->currentPath;
                const char sep=panel->isAndroid?'/':'\\';
                if(!full.empty()&&full.back()!=sep)full+=sep;
                full+=name;
                field("Path",full);
                const bool mcraw=name.size()>6&&_stricmp(name.c_str()+name.size()-6,".mcraw")==0;
                ImGui::BeginDisabled(!panelAvailable(*panel));
                if(mcraw&&action("Play",ui::Icon::Play,ui::Appearance::Primary))playMcraw(*panel,index);
                if(mcraw&&action("Open frames to extract DNGs",ui::Icon::Folder)) {
                    if(panel->isAndroid)navigateToDirectory(*panel,full);
                    else requestMcrawMount(*panel,full);
                    m_workspaceDrawer=0;
                }
                if(action("Rename",ui::Icon::Pencil)){m_contextPanel=panel;m_contextIndex=index;strcpy_s(m_renameBuf,name.c_str());m_showRenamePopup=true;}
                if(action("Copy path",ui::Icon::Copy))ImGui::SetClipboardText(full.c_str());
                ImGui::EndDisabled();
            }
        }
    }
    if(ImGui::IsWindowFocused(ImGuiFocusedFlags_RootAndChildWindows)&&ImGui::IsKeyPressed(ImGuiKey_Escape))m_workspaceDrawer=0;
    ImGui::EndChild();
}
