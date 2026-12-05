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
    auto& session = deviceSession(slot);
    bool pending = session.rootRequestPending;
    bool root = session.connected && session.client.useRoot();
    bool canChange = canChangeDeviceRoot(slot);
    ImGui::BeginDisabled(pending || (!root && !canChange));
    const char* hint = pending ? "Approve the root request on your phone." :
        root ? "Root access is active. Browse the filesystem or disable root." :
        canChange ? "Request root access on this device and open /. The phone must already be rooted." :
        "Connect the device, finish its transfers and unmount its drive before changing root access.";
    if (ui::button(pending ? "ROOT..." : root ? "ROOT ON" : "ROOT", ui::Icon::None,
            root ? ui::Appearance::Selected : ui::Appearance::Secondary, ImVec2(0, ui::controlHeight()), hint)) {
        if (root) ImGui::OpenPopup("##RootActions");
        else requestDeviceRoot(slot, true, panel);
    }
    ImGui::EndDisabled();
    if (ImGui::BeginPopup("##RootActions")) {
        ImGui::TextUnformatted("Root access is active");
        ImGui::Separator();
        if (panel && ImGui::MenuItem("Open filesystem /")) navigateToDirectory(*panel, "/");
        if (ImGui::MenuItem("Disable root access", nullptr, false, canChange)) requestDeviceRoot(slot, false);
        ImGui::EndPopup();
    }
}

void App::renderWorkspaceHeader() {
    const float s = ui::scale();
    const float height = ui::controlHeight()+16*s;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(18*s,8*s));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding, 0);
    ImGui::PushStyleColor(ImGuiCol_ChildBg,ImVec4(0,0,0,0));
    ImGui::BeginChild("##WorkspaceHeader", ImVec2(0,height), ImGuiChildFlags_None, ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_AlwaysUseWindowPadding);
    ImDrawList* headerDraw=ImGui::GetWindowDrawList();
    const ImVec2 headerPos=ImGui::GetWindowPos();
    const float headerWidth=ImGui::GetWindowWidth();
    headerDraw->AddLine(ImVec2(headerPos.x,headerPos.y+height-1),ImVec2(headerPos.x+headerWidth,headerPos.y+height-1),ImGui::GetColorU32(ImGuiCol_Border));
    const float centerY=headerPos.y+height*0.5f;

    const char* title="Files";
    switch(currentWorkspace()) {
    case Workspace::Settings: title="Settings"; break;
    case Workspace::Apps: title="Apps"; break;
    case Workspace::Backups: title="Backups"; break;
    case Workspace::Devices: title="Devices"; break;
    default: break;
    }
    ImFont* titleFont=ui::semiboldFont?ui::semiboldFont:ImGui::GetFont();
    const float titleSize=ImGui::GetFontSize()*1.15f;
    const ImVec2 titleExtent=titleFont->CalcTextSizeA(titleSize,FLT_MAX,0,title);
    headerDraw->AddText(titleFont,titleSize,ImVec2(std::round(headerPos.x+18*s),std::round(centerY-titleExtent.y*0.5f)),ImGui::GetColorU32(ImGuiCol_Text),title);

    int ready=0;
    for (int i=0;i < deviceSessionCount();++i) if (deviceSession(i).connected&&deviceSession(i).client.isServerRunning()) ++ready;
    std::string deviceLabel=ready==0?"No phone":std::to_string(ready)+(ready==1?" phone":" phones");
    const ImVec2 deviceText=ImGui::CalcTextSize(deviceLabel.c_str());
    const ImVec2 pillSize(std::round(deviceText.x+40*s),ui::controlHeight());
    const float pillX=headerPos.x+headerWidth-18*s-pillSize.x;

    // Command search field, centered between the title and the phone pill.
    {
        const float left=headerPos.x+18*s+titleExtent.x+24*s;
        const float right=pillX-16*s;
        const float searchW=std::min(440*s,right-left);
        if(searchW>120*s) {
            const float x=std::max(left,headerPos.x+(headerWidth-searchW)*0.5f);
            const float w=std::min(searchW,right-x);
            const ImVec2 a(std::round(x),std::round(centerY-ui::controlHeight()*0.5f));
            ImGui::SetCursorScreenPos(a);
            if(ImGui::InvisibleButton("##CommandSearch",ImVec2(w,ui::controlHeight()))) m_showCommandPalette=true;
            const bool hovered=ImGui::IsItemHovered();
            if(hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
            const ImVec2 b(a.x+w,a.y+ui::controlHeight());
            headerDraw->AddRectFilled(a,b,ImGui::GetColorU32(hovered?ImGuiCol_FrameBgHovered:ImGuiCol_FrameBg),6*s);
            headerDraw->AddRect(a,b,ImGui::GetColorU32(ImGuiCol_Border),6*s);
            const ImU32 muted=ImGui::GetColorU32(ImGuiCol_TextDisabled);
            ui::icon(ui::Icon::Search,ImVec2(a.x+10*s,centerY-8*s),16*s,muted);
            const char* key="Ctrl+K";
            const ImVec2 keySize=ImGui::CalcTextSize(key);
            const ImVec2 capMin(std::round(b.x-8*s-keySize.x-12*s),std::round(centerY-keySize.y*0.5f-3*s));
            const ImVec2 capMax(b.x-8*s,capMin.y+keySize.y+6*s);
            headerDraw->AddRect(capMin,capMax,ImGui::GetColorU32(ImGuiCol_Border),4*s);
            headerDraw->AddText(ImVec2(capMin.x+6*s,capMin.y+3*s),muted,key);
            ui::drawTextClipped(ImVec2(a.x+34*s,std::round(centerY-ImGui::GetTextLineHeight()*0.5f)),"Search commands",
                capMin.x-12*s-(a.x+34*s),muted);
        }
    }

    {
        ui::PanelStyle theme(m_resolvedLightTheme);
        const ImVec4 ink=ready>0?theme.green:theme.muted;
        const ImVec2 pillPos(std::round(pillX),std::round(centerY-pillSize.y*0.5f));
        ImGui::SetCursorScreenPos(pillPos);
        if(ImGui::InvisibleButton("##Devices",pillSize)) ImGui::OpenPopup("##WorkspaceDevices");
        const bool hovered=ImGui::IsItemHovered();
        if(hovered) ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
        const ImVec2 pillMax(pillPos.x+pillSize.x,pillPos.y+pillSize.y);
        headerDraw->AddRectFilled(pillPos,pillMax,ImGui::GetColorU32(hovered?ImGuiCol_ButtonHovered:ImGuiCol_Button),6*s);
        headerDraw->AddRect(pillPos,pillMax,ImGui::GetColorU32(ImGuiCol_Border),6*s);
        headerDraw->AddCircleFilled(ImVec2(pillPos.x+16*s,centerY),4*s,ImGui::GetColorU32(ink));
        headerDraw->AddText(ImVec2(pillPos.x+28*s,std::round(centerY-deviceText.y*0.5f)),ImGui::GetColorU32(ImGuiCol_Text),deviceLabel.c_str());
    }
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10*ui::scale(), 10*ui::scale()));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(10*ui::scale(), 9*ui::scale()));
    if (ImGui::BeginPopup("##WorkspaceDevices")) {
        for (int slot=0;slot < deviceSessionCount();++slot) {
            if (deviceSession(slot).serial.empty()) continue;
            std::string name=deviceDisplayName(slot)+(deviceSession(slot).connected?"":" (disconnected)")+"##device"+std::to_string(slot);
            if (ImGui::MenuItem(name.c_str())) { m_detailsDeviceSlot=slot; m_workspaceDrawer=2; }
        }
        ImGui::Separator();
        if (ImGui::MenuItem("Connect a device...")) switchWorkspace(Workspace::Devices);
        if (ImGui::MenuItem("Pair over WiFi...")) openWifiPairing();
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar(2);
    ImGui::EndChild();
    ImGui::PopStyleColor();
    ImGui::PopStyleVar(2);
}

void App::renderWorkspaceToolbar() {
    const float s=ui::scale();
    FilePanel& source=m_lastFocusedPanel==&m_leftPanel?m_leftPanel:m_rightPanel;
    FilePanel& destination=&source==&m_leftPanel?m_rightPanel:m_leftPanel;
    bool fileView=!source.isApps&&!source.isConnections;
    bool hasSelection=fileView&&!source.selectedIndices.empty();
    bool canTransfer=hasSelection&&panelAvailable(source)&&panelAvailable(destination)&&!destination.isApps;
    if (source.isAndroid&&destination.isAndroid&&source.deviceSlot==destination.deviceSlot) canTransfer=false;
    bool canMove=canTransfer&&!source.isAndroid&&!destination.isAndroid;
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(16*s,6*s));
    ImGui::PushStyleVar(ImGuiStyleVar_ChildRounding,0);
    ImGui::PushStyleColor(ImGuiCol_ChildBg,ImVec4(0,0,0,0));
    ImGui::BeginChild("##WorkspaceToolbar",ImVec2(0,ui::controlHeight()+12*s),ImGuiChildFlags_None,ImGuiWindowFlags_NoScrollbar|ImGuiWindowFlags_AlwaysUseWindowPadding);
    bool wide=ImGui::GetWindowWidth()>900*ui::textScale();
    {
        const float chipWidth=(wide?190.0f:130.0f)*s;
        const ImVec2 chip=ImGui::GetCursorScreenPos();
        const float textY=std::round(chip.y+(ui::controlHeight()-ImGui::GetTextLineHeight())*0.5f);
        if(hasSelection) {
            const std::string text=std::to_string(source.selectedIndices.size())+" selected, "+formatSize(source.selectedFileSize());
            ui::drawTextClipped(ImVec2(chip.x,textY),text,chipWidth,ImGui::GetColorU32(ImGuiCol_Text));
        } else {
            ui::drawTextClipped(ImVec2(chip.x,textY),"No selection",chipWidth,ImGui::GetColorU32(ImGuiCol_TextDisabled));
        }
        ImGui::Dummy(ImVec2(chipWidth,ui::controlHeight()));
    }
    ImGui::SameLine(0,10*s);
    ImGui::BeginDisabled(!canTransfer);
    std::string name=panelDisplayName(destination);
    std::string copyLabel="Copy to "+name;
    const float copyWidth=std::min(260*s,ImGui::CalcTextSize(copyLabel.c_str()).x+48*s);
    if(ui::button(copyLabel.c_str(),ui::Icon::Copy,ui::Appearance::Primary,ImVec2(copyWidth,ui::controlHeight()),
            source.isAndroid?"Copy selection (F7)":"Copy selection (F6)")) startWorkspaceTransfer(false);
    ImGui::EndDisabled();
    if(wide) {
        ImGui::SameLine(0,6*s); ImGui::BeginDisabled(!canMove);
        if(ui::button("Move",ui::Icon::Move,ui::Appearance::Secondary,ImVec2(0,ui::controlHeight()),"Move between local folders")) startWorkspaceTransfer(true);
        ImGui::EndDisabled();
        const bool canRename=hasSelection&&source.selectedIndices.size()==1&&panelAvailable(source);
        ImGui::SameLine(0,6*s); ImGui::BeginDisabled(!canRename);
        if(ui::button("Rename",ui::Icon::Pencil,ui::Appearance::Secondary,ImVec2(0,ui::controlHeight()),"Rename (F2)")) {
            m_contextPanel=&source; m_contextIndex=*source.selectedIndices.begin(); strcpy_s(m_renameBuf,source.entryName(m_contextIndex).c_str()); m_showRenamePopup=true;
        }
        ImGui::EndDisabled();
        ImGui::SameLine(0,6*s); ImGui::BeginDisabled(!hasSelection||!panelAvailable(source));
        if(ui::button("Delete",ui::Icon::Trash,ui::Appearance::Secondary,ImVec2(0,ui::controlHeight()),"Delete (Del)")) {
            m_contextPanel=&source; m_contextIndex=*source.selectedIndices.begin(); m_deletePermanent=false; m_showDeleteConfirm=true;
        }
        ImGui::EndDisabled();
        ImGui::SameLine(0,6*s); ImGui::BeginDisabled(!fileView||!panelAvailable(source));
        if(ui::button("New folder",ui::Icon::Plus,ui::Appearance::Secondary,ImVec2(0,ui::controlHeight()))) { m_contextPanel=&source; m_newFolderName[0]=0; m_showNewFolderPopup=true; }
        ImGui::EndDisabled();
    }
    ImGui::SameLine(0,4*s);
    if(ui::button("##FileActions",ui::Icon::More,ui::Appearance::Quiet,ImVec2(ui::controlHeight(),ui::controlHeight()),"More actions")) ImGui::OpenPopup("##FileActionsMenu");
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10*ui::scale(), 10*ui::scale()));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(10*ui::scale(), 9*ui::scale()));
    if(ImGui::BeginPopup("##FileActionsMenu")) {
        if(ImGui::MenuItem("Move to other pane",nullptr,false,canMove)) startWorkspaceTransfer(true);
        if(ImGui::MenuItem("Rename...","F2",false,hasSelection&&source.selectedIndices.size()==1&&panelAvailable(source))) {
            m_contextPanel=&source; m_contextIndex=*source.selectedIndices.begin(); strcpy_s(m_renameBuf,source.entryName(m_contextIndex).c_str());m_showRenamePopup=true;
        }
        if(ImGui::MenuItem("Delete...","Del",false,hasSelection&&panelAvailable(source))) {
            m_contextPanel=&source;m_contextIndex=*source.selectedIndices.begin();m_deletePermanent=false;m_showDeleteConfirm=true;
        }
        if(ImGui::MenuItem("New folder...",nullptr,false,fileView&&panelAvailable(source))) {
            m_contextPanel=&source;m_newFolderName[0]=0;m_showNewFolderPopup=true;
        }
        ImGui::Separator();
        if(ImGui::MenuItem("Show hidden files",nullptr,source.showHidden)) { source.showHidden=!source.showHidden;source.needsRefresh=true; }
        if(ImGui::MenuItem("Selection details",nullptr,false,hasSelection)) m_workspaceDrawer=1;
        ImGui::Separator();
        if(ImGui::MenuItem("All commands","Ctrl+K")) m_showCommandPalette=true;
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar(2);
    float trailingWidth=ImGui::CalcTextSize("Compare").x+48*s+18*s;
    ImGui::SameLine(std::max(ImGui::GetCursorPosX()+8*s,ImGui::GetWindowWidth()-trailingWidth));
    ImGui::BeginDisabled(!fileView||destination.isApps||destination.isConnections);
    if(ui::button("Compare",ui::Icon::Compare,m_compareEnabled?ui::Appearance::Selected:ui::Appearance::Secondary,ImVec2(0,ui::controlHeight()))) {
        m_compareEnabled=!m_compareEnabled;m_compareDirty=true;
    }
    ImGui::EndDisabled();
    ImGui::EndChild();ImGui::PopStyleColor();ImGui::PopStyleVar(2);
}

void App::renderPaneHeader(FilePanel& panel, PanelSide side) {
    const float s=ui::scale();
    ImGui::PushID(&panel);
    std::string title=panelDisplayName(panel);
    std::string caption=panel.isConnections?"USB and wireless connections":"Local storage";
    if(panel.isAndroid||panel.isApps) {
        int slot=panel.deviceSlot;
        caption=panelAvailable(panel)?"Connected":"Disconnected";
        if (!panel.pendingDeviceSerial.empty()) caption=panel.deviceOpenError.empty()?"Opening files...":"Connection unavailable";
        if(panelAvailable(panel)) {
            auto& client=deviceSession(slot).client;
            if(companion::isSerial(deviceSession(slot).serial))
                caption+=client.isDirectConnection()?"  /  Companion app, WiFi":"  /  Companion app, USB";
            else caption+=client.isDirectConnection()?"  /  Direct connection":"  /  ADB";
            if(slot==0&&m_dualChannelAvailable)caption+=" + "+m_secondaryChannelType;
        }
    }
    ImVec2 origin=ImGui::GetCursorScreenPos();
    float width=ImGui::GetContentRegionAvail().x;
    bool showRoot = panel.isAndroid && !panel.isApps && !panel.isConnections && panel.pendingDeviceSerial.empty();
    float rootWidth = showRoot ? ImGui::CalcTextSize(deviceSession(panel.deviceSlot).rootRequestPending ? "ROOT..." :
        deviceSession(panel.deviceSlot).client.useRoot() ? "ROOT ON" : "ROOT").x + 28*s : 0;
    float headerHeight = std::max(44*s, ImGui::GetFontSize() + 12*ui::textScale() + 14*s);
    if (showRoot && deviceSession(panel.deviceSlot).rootRequestPending) caption = "Changing root access...";
    float locationWidth = std::max(40*s, width - 40*s - rootWidth);
    if(ui::button("##PaneLocation",ui::Icon::None,ui::Appearance::Quiet,ImVec2(locationWidth,headerHeight),"Choose a location"))
        ImGui::OpenPopup("##PaneLocationMenu");
    ui::PanelStyle paneTheme(m_resolvedLightTheme);
    const bool phonePane=panel.isAndroid||panel.isApps||panel.isConnections;
    const float tileSize=36*s/paneTheme.s;
    paneTheme.tile(phonePane?ui::Icon::Phone:ui::Icon::Computer,ImVec2(origin.x,origin.y+(headerHeight-36*s)*0.5f),tileSize,
        phonePane?ImGui::GetStyleColorVec4(ImGuiCol_CheckMark):paneTheme.blue);
    float textWidth=std::max(1.0f,locationWidth-62*s);
    if(ui::semiboldFont)ImGui::PushFont(ui::semiboldFont);
    ui::drawTextClipped(ImVec2(origin.x+44*s,origin.y+4*s),title,textWidth,ImGui::GetColorU32(ImGuiCol_Text));
    float arrowX=origin.x+44*s+std::min(textWidth,ImGui::CalcTextSize(title.c_str()).x)+6*s;
    if(ui::semiboldFont)ImGui::PopFont();
    ui::icon(ui::Icon::Down,ImVec2(arrowX,origin.y+4*s),14*s,ImGui::GetColorU32(ImGuiCol_TextDisabled));
    {
        const bool online=!phonePane||panelAvailable(panel);
        const float captionSize=12*ui::textScale();
        const float captionY=origin.y+ImGui::GetFontSize()+11*s;
        ImGui::GetWindowDrawList()->AddCircleFilled(ImVec2(origin.x+47*s,captionY+captionSize*0.55f),3*s,
            ImGui::GetColorU32(online?(phonePane?paneTheme.green:paneTheme.muted):paneTheme.gold));
        ui::drawTextClipped(ImVec2(origin.x+55*s,captionY),caption,
            std::max(1.0f,locationWidth-60*s),ImGui::GetColorU32(ImGuiCol_TextDisabled),captionSize);
    }
    if (showRoot) {
        ImGui::SameLine(0,8*s);
        ImGui::SetCursorScreenPos(ImVec2(origin.x + locationWidth + 8*s, origin.y + (headerHeight-ui::controlHeight())*0.5f));
        renderDeviceRootButton(panel.deviceSlot, &panel);
    }
    ImGui::SameLine(0,8*s);
    ImGui::SetCursorPosY(ImGui::GetCursorPosY()+6*s);
    if(ui::button("##PaneInfo",ui::Icon::Info,ui::Appearance::Quiet,ImVec2(32*s,32*s),panel.isAndroid||panel.isApps?"Device details":"Local file details")) {
        if(panel.isAndroid||panel.isApps){m_detailsDeviceSlot=panel.deviceSlot;m_workspaceDrawer=2;}
        else{m_lastFocusedPanel=&panel;m_workspaceDrawer=1;}
    }
    ImGui::SetNextWindowSizeConstraints(ImVec2(280*s,0),ImVec2(460*s,500*s));
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(10*ui::scale(), 10*ui::scale()));
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(10*ui::scale(), 9*ui::scale()));
    if(ImGui::BeginPopup("##PaneLocationMenu")) {
        if(!panel.isApps&&ImGui::Selectable("This PC",!panel.isAndroid&&!panel.isConnections)) switchPanelMode(panel,false);
        for(int slot=0;slot < deviceSessionCount();++slot) {
            if(deviceSession(slot).serial.empty()&&!deviceSession(slot).connected) continue;
            std::string serial=deviceSession(slot).serial;
            std::string suffix=serial.size()>6?serial.substr(serial.size()-6):serial;
            std::string label=deviceDisplayName(slot)+" ("+suffix+")"+(!deviceSession(slot).connected?(deviceForSlot(slot).isConnecting()?" [preparing]":" [offline]"):"")+"##"+std::to_string(slot);
            if(ImGui::Selectable(label.c_str(),(panel.isAndroid||panel.isApps)&&panel.deviceSlot==slot)) {
                panel.pendingDeviceSerial.clear();panel.pendingDeviceName.clear();panel.deviceOpenError.clear();
                if(panel.isApps) {
                    panel.deviceSlot=slot;panel.appEntries.clear();panel.selectedIndices.clear();panel.needsRefresh=true;
                } else {
                    openDeviceSession(panel, slot);
                }
            }
        }
        ImGui::Separator();
        if(ImGui::Selectable("Connect a device...")) {
            m_showConnectionsWorkspace=true;m_showAppsWorkspace=m_showBackupManager=false;m_connectionsWorkspacePanel.isConnections=true;
        }
        ImGui::EndPopup();
    }
    ImGui::PopStyleVar(2);
    ImGui::Separator();
    ImGui::PopID();
}

void App::renderPaneNavigation(FilePanel& panel) {
    const float s=ui::scale();
    const float height=std::max(ui::controlHeight(28), ImGui::GetFrameHeight());
    bool requestEdit=m_lastFocusedPanel==&panel && ImGui::GetIO().KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_L);
    if(requestEdit){panel.editingPath=true;panel.pathFocusRequested=true;strcpy_s(panel.pathInput,panel.currentPath.c_str());}
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(0,0));
    ImGui::BeginChild("##PaneNavigation",ImVec2(0,height),ImGuiChildFlags_None,ImGuiWindowFlags_NoScrollbar);
    ImGui::PopStyleVar();
    auto history=[&](int step) {
        panel.navHistoryPos += step;
        const std::string path = panel.navHistory[panel.navHistoryPos];
        navigateToDirectory(panel, path);
        strcpy_s(panel.pathInput, panel.currentPath.c_str());
    };
    ImGui::BeginDisabled(panel.navHistoryPos<=0);
    if(ui::button("##Back",ui::Icon::Back,ui::Appearance::Quiet,ImVec2(26*s,28*s),"Back"))history(-1);
    ImGui::EndDisabled();ImGui::SameLine(0,0);
    ImGui::BeginDisabled(panel.navHistoryPos<0||panel.navHistoryPos+1>=(int)panel.navHistory.size());
    if(ui::button("##Forward",ui::Icon::Forward,ui::Appearance::Quiet,ImVec2(26*s,28*s),"Forward"))history(1);
    ImGui::EndDisabled();ImGui::SameLine(0,0);
    if(ui::button("##Up",ui::Icon::Up,ui::Appearance::Quiet,ImVec2(26*s,28*s),"Up one folder"))navigateUp(panel);
    ImGui::SameLine(0,5*s);
    float available=ImGui::GetContentRegionAvail().x;
    if(panel.editingPath) {
        ImGui::SetNextItemWidth(available);
        if(requestEdit || panel.pathFocusRequested){ImGui::SetKeyboardFocusHere();panel.pathFocusRequested=false;}
        if(ImGui::InputText("##FolderPath",panel.pathInput,sizeof(panel.pathInput),ImGuiInputTextFlags_EnterReturnsTrue|ImGuiInputTextFlags_AutoSelectAll)) {
            std::string path=panel.pathInput;
            if(!path.empty()){navigateToDirectory(panel,path);panel.editingPath=false;}
        }
        if(ImGui::IsKeyPressed(ImGuiKey_Escape))panel.editingPath=false;
    } else {
        std::vector<std::pair<std::string,std::string>> crumbs;
        std::string path=panel.currentPath;
        char separator=panel.isAndroid?'/':'\\';
        size_t offset=0;
        if(panel.isAndroid&&path.starts_with('/')){crumbs.push_back({"/","/"});offset=1;}
        else if(path.size()>=3&&path[1]==':'){crumbs.push_back({path.substr(0,2),path.substr(0,3)});offset=3;}
        while(offset<path.size()){
            size_t next=path.find(separator,offset);if(next==std::string::npos)next=path.size();
            if(next>offset)crumbs.push_back({path.substr(offset,next-offset),path.substr(0,next)});
            offset=next+1;
        }
        float total=0;for(auto& crumb:crumbs)total+=ImGui::CalcTextSize(crumb.first.c_str()).x+34*s;
        bool condensed=total>available-40*s;
        if(condensed) {
            if(ui::button("##ParentFolders",ui::Icon::More,ui::Appearance::Quiet,ImVec2(28*s,28*s),"Parent folders"))ImGui::OpenPopup("##ParentFolderMenu");
            if(ImGui::BeginPopup("##ParentFolderMenu")) {
                for(auto& crumb:crumbs)if(ImGui::MenuItem(crumb.second.c_str()))navigateToDirectory(panel,crumb.second);
                ImGui::EndPopup();
            }
            ImGui::SameLine(0,2*s);
        }
        {
            const ImVec2 barMin=ImGui::GetCursorScreenPos();
            const ImVec2 barMax(ImGui::GetWindowPos().x+ImGui::GetWindowWidth()-36*s,barMin.y+28*s);
            if(barMax.x>barMin.x+20*s) {
                ImGui::GetWindowDrawList()->AddRectFilled(barMin,barMax,ImGui::GetColorU32(ImGuiCol_FrameBg),6*s);
                ImGui::GetWindowDrawList()->AddRect(barMin,barMax,ImGui::GetColorU32(ImGuiCol_Border),6*s);
            }
            ImGui::SetCursorScreenPos(ImVec2(barMin.x+3*s,barMin.y+2*s));
        }
        size_t first=condensed&&!crumbs.empty()?crumbs.size()-1:0;
        for(size_t i=first;i<crumbs.size();++i){
            if(i>first){
                ImGui::SameLine(0,0);
                const ImVec2 chevron=ImGui::GetCursorScreenPos();
                ui::icon(ui::Icon::Forward,ImVec2(chevron.x+1*s,chevron.y+(24*s-12*s)*0.5f+1.5f*s),12*s,ImGui::GetColorU32(ImGuiCol_TextDisabled));
                ImGui::Dummy(ImVec2(14*s,24*s));
                ImGui::SameLine(0,0);
            }
            ImGui::PushID((int)i);
            float remaining=std::max(24*s,ImGui::GetContentRegionAvail().x-40*s);
            float width=std::min(remaining,ImGui::CalcTextSize(crumbs[i].first.c_str()).x+18*s);
            const bool last=i+1==crumbs.size();
            if(last) ImGui::PushStyleColor(ImGuiCol_TextDisabled,ImGui::GetStyleColorVec4(ImGuiCol_Text));
            if(ui::button(crumbs[i].first.c_str(),ui::Icon::None,ui::Appearance::Quiet,ImVec2(width,24*s),crumbs[i].second.c_str()))navigateToDirectory(panel,crumbs[i].second);
            if(last) ImGui::PopStyleColor();
            ImGui::PopID();
        }
        ImGui::SameLine(std::max(ImGui::GetCursorPosX(),ImGui::GetWindowWidth()-32*s));
        if(ui::button("##EditPath",ui::Icon::Pencil,ui::Appearance::Quiet,ImVec2(28*s,28*s),"Edit folder path (Ctrl+L)")){panel.editingPath=true;panel.pathFocusRequested=true;strcpy_s(panel.pathInput,panel.currentPath.c_str());}
    }
    ImGui::EndChild();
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
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(18*s,12*s));
    ImGui::PushStyleColor(ImGuiCol_ChildBg,ImGui::GetStyleColorVec4(ImGuiCol_ChildBg));
    ImGui::BeginChild("##TransferDock",ImVec2(0,height),ImGuiChildFlags_AlwaysUseWindowPadding,
        ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoScrollWithMouse);
    ImGui::PopStyleColor();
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
        const float textY = std::round(top + (h - ImGui::GetTextLineHeight()) * 0.5f);
        ImFont* bold = ui::semiboldFont ? ui::semiboldFont : ImGui::GetFont();
        draw->AddText(bold, ImGui::GetFontSize(), ImVec2(left, textY), text, "Transfers");
        const float titleW = bold->CalcTextSizeA(ImGui::GetFontSize(), FLT_MAX, 0, "Transfers").x;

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
        float actionsW = h;  // collapse button
        for (const auto& action : actions)
            if (action.show) actionsW += ImGui::CalcTextSize(action.label).x + 48*s + 6*s;
        float x = right - actionsW;
        ui::drawTextClipped(ImVec2(left + titleW + 14*s, textY), source+"  >  "+destination,
            std::max(0.0f, x - 14*s - (left + titleW + 14*s)), muted);
        for (const auto& action : actions) {
            if (!action.show) continue;
            const float w = ImGui::CalcTextSize(action.label).x + 48*s;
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
            x += w + 6*s;
        }
        ImGui::SetCursorScreenPos(ImVec2(std::round(x), top));
        if (ui::button("##DockCollapse", ui::Icon::Down, ui::Appearance::Quiet, ImVec2(h, h), "Hide panel")) m_transferDockCollapsed = true;
        ImGui::SetCursorScreenPos(ImVec2(left, top + h + 8*s));
    }

    // Now: status, name, amount and progress.
    {
        const float top = ImGui::GetCursorScreenPos().y;
        const float textY = std::round(top + (row - ImGui::GetTextLineHeight()) * 0.5f);
        draw->AddCircleFilled(ImVec2(left + 4*s, top + row * 0.5f), 4*s, ImGui::GetColorU32(tone));
        const float statusW = ImGui::CalcTextSize(status.c_str()).x;
        draw->AddText(ImVec2(left + 16*s, textY), ImGui::GetColorU32(tone), status.c_str());
        std::string trailing = amount;
        if (!rate.empty()) trailing += trailing.empty() ? rate : "    " + rate;
        const float trailingW = ImGui::CalcTextSize(trailing.c_str()).x;
        draw->AddText(ImVec2(right - trailingW, textY), muted, trailing.c_str());
        const float nameX = left + 16*s + statusW + 12*s;
        ui::drawTextClipped(ImVec2(nameX, textY), name, std::max(0.0f, right - trailingW - 16*s - nameX), text);

        const float barY = top + row + 4*s;
        const float progress = completed ? 1.0f : state == BatchState::Verifying ? batch->crcProgress.load() : batch->totalProgress.load();
        draw->AddRectFilled(ImVec2(left, barY), ImVec2(right, barY + 6*s), ImGui::GetColorU32(ImGuiCol_FrameBgHovered), 3*s);
        if (preparing || cancelling || state == BatchState::Queued) {
            const float t = std::fmod((float)ImGui::GetTime() * 0.6f, 1.0f);
            const float segment = width * 0.25f;
            const float a = left + (width + segment) * t - segment;
            draw->AddRectFilled(ImVec2(std::max(left, a), barY), ImVec2(std::min(right, a + segment), barY + 6*s), ImGui::GetColorU32(tone), 3*s);
        } else if (progress > 0) {
            draw->AddRectFilled(ImVec2(left, barY), ImVec2(left + width * std::clamp(progress, 0.0f, 1.0f), barY + 6*s), ImGui::GetColorU32(tone), 3*s);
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
    ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding,ImVec2(16*s,14*s));
    ImGui::BeginChild("##Inspector",ImVec2(width,height),ImGuiChildFlags_Borders|ImGuiChildFlags_AlwaysUseWindowPadding);
    ImGui::PopStyleVar();
    ImDrawList* draw=ImGui::GetWindowDrawList();
    const float inner=ImGui::GetContentRegionAvail().x;
    const float line=ImGui::GetTextLineHeight();
    // Header
    {
        const ImVec2 p=ImGui::GetCursorScreenPos();
        ImFont* bold=ui::semiboldFont?ui::semiboldFont:ImGui::GetFont();
        const char* title=m_workspaceDrawer==1?"Details":"Device";
        draw->AddText(bold,ImGui::GetFontSize(),ImVec2(p.x,std::round(p.y+(h-line)*0.5f)),theme.color(theme.text),title);
        ImGui::SetCursorScreenPos(ImVec2(p.x+inner-h,p.y));
        if(ui::button("##CloseDrawer",ui::Icon::Close,ui::Appearance::Quiet,ImVec2(h,h),"Close (Esc)"))m_workspaceDrawer=0;
        ImGui::SetCursorScreenPos(ImVec2(p.x,p.y+h+10*s));
        draw->AddLine(ImVec2(p.x-16*s,p.y+h+4*s),ImVec2(p.x+inner+16*s,p.y+h+4*s),theme.color(theme.border));
    }
    // Label above value, value clipped to one line with a tooltip.
    auto field=[&](const char* label,const std::string& value) {
        const ImVec2 p=ImGui::GetCursorScreenPos();
        draw->AddText(ImVec2(p.x,p.y),theme.color(theme.muted),label);
        ui::drawTextClipped(ImVec2(p.x,p.y+line+3*s),value.empty()?std::string("-"):value,inner,theme.color(theme.text));
        ImGui::Dummy(ImVec2(inner,line*2+3*s));
        if(ImGui::IsItemHovered()&&ImGui::CalcTextSize(value.c_str()).x>inner)ImGui::SetTooltip("%s",value.c_str());
        ImGui::Dummy(ImVec2(1,8*s));
    };
    auto action=[&](const char* label,ui::Icon icon,ui::Appearance look=ui::Appearance::Secondary,const char* hint=nullptr) {
        const bool pressed=ui::button(label,icon,look,ImVec2(inner,h),hint);
        ImGui::Dummy(ImVec2(1,2*s));
        return pressed;
    };
    auto group=[&](const char* title) {
        ImGui::Dummy(ImVec2(1,6*s));
        const ImVec2 p=ImGui::GetCursorScreenPos();
        draw->AddText(p,theme.color(theme.muted),title);
        ImGui::Dummy(ImVec2(inner,line+6*s));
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
            draw->AddText(ImVec2(p.x,std::round(p.y+(h-line)*0.5f)),theme.color(theme.text),label);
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
        if(action("Pair over WiFi",ui::Icon::Link))openWifiPairing();
        ImGui::BeginDisabled(!connected);
        if(action("Switch to WiFi",ui::Icon::Wand)){if(!m_wizardBusy)m_wizardSerial=serial;openWifiWizard();}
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
                    const float tile=40*s;
                    theme.tile(dir?ui::Icon::Folder:ui::Icon::File,p,tile/theme.s,dir?theme.gold:theme.blue);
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
                if(mcraw&&action("Browse frames",ui::Icon::Folder,ui::Appearance::Primary)) {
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
