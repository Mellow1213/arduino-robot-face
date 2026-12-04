using System;
using System.Collections.Generic;
using System.Drawing;
using System.IO;
using System.IO.Ports;
using System.Text;
using System.Windows.Forms;
using EventResetMode = System.Threading.EventResetMode;
using EventWaitHandle = System.Threading.EventWaitHandle;

internal sealed class FaceTester : Form
{
    private static readonly Color WindowColor = Color.FromArgb(24, 27, 31);
    private static readonly Color PanelColor = Color.FromArgb(36, 41, 47);
    private static readonly Color TextColor = Color.FromArgb(238, 242, 245);
    private static readonly Color AmberColor = Color.FromArgb(255, 186, 92);
    private static readonly Color GreenColor = Color.FromArgb(134, 226, 171);
    private static readonly Color FailureColor = Color.FromArgb(244, 153, 145);
    private const int MaxAnimationNameLength = 40;
    private const int CompletionClip = 1;
    private const string CompletionEvent = @"Local\AmberRobotFaceTester.TaskDone.v1";
    private static readonly string NamesPath = Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
        "AmberRobotFaceTester", "animation-names.tsv");
    private static readonly string[] DefaultAnimationNames =
    {
        "눈 깜빡임", "왼쪽 보기", "오른쪽 보기",
        "느린 깜빡임", "윙크", "미소 번짐", "고개 갸웃", "좌우 살피기",
        "가벼운 끄덕임", "눈웃음", "올려다보기",
        "로그인 인사", "첫 로그인 인사", "눈 뜨기", "화난 표정"
    };

    private enum FaceMode { Sleeping, PasswordEntry, LoginFailed, LoggedOut, LoggedIn }

    private readonly ComboBox ports = new ComboBox();
    private readonly Button refresh = MakeButton("새로 고침");
    private readonly Button connect = MakeButton("연결");
    private readonly Button typing = MakeButton("입력 시작");
    private readonly Button login = MakeButton("로그인 성공");
    private readonly Button loginFailure = MakeButton("로그인 실패");
    private readonly Button logout = MakeButton("로그아웃");
    private readonly Button testAlert = MakeButton("완료 알림 테스트");
    private readonly TableLayoutPanel animationPanel = new TableLayoutPanel();
    private readonly Label animationHeading = new Label();
    private readonly Button editNames = MakeButton("이름 편집");
    private readonly Dictionary<int, Button> animationButtons = new Dictionary<int, Button>();
    private readonly ToolTip animationTips = new ToolTip();
    private Dictionary<int, string> animationNames = new Dictionary<int, string>();
    private readonly Random random = new Random();
    private readonly Label status = new Label();
    private readonly TextBox log = new TextBox();
    private readonly Timer receiver = new Timer();
    private readonly StringBuilder receiveLine = new StringBuilder();

    private SerialPort serial;
    private EventWaitHandle completionSignal;
    private bool completionPending;
    private bool supportsLoginResults;
    private FaceMode? confirmedMode;
    private bool waitingForBoot;
    private FaceMode? pendingMode;
    private DateTime bootReadyAt;
    private DateTime deadline;
    private int previewClip;
    private DateTime previewDeadline;
    private bool previewStarted;
    private bool editingNames;

    [STAThread]
    private static void Main(string[] args)
    {
        if (args.Length > 0 && args[0] == "--notify-done")
        {
            EventWaitHandle signal;
            if (EventWaitHandle.TryOpenExisting(CompletionEvent, out signal))
            {
                using (signal) signal.Set();
            }
            return;
        }

        Application.EnableVisualStyles();
        Application.SetCompatibleTextRenderingDefault(false);
        Application.Run(new FaceTester());
    }

    private FaceTester()
    {
        Text = "Amber Robot Face";
        StartPosition = FormStartPosition.CenterScreen;
        ClientSize = new Size(620, 590);
        MinimumSize = new Size(570, 560);
        AutoScaleMode = AutoScaleMode.Dpi;
        Font = new Font("Malgun Gothic", 10F);
        BackColor = WindowColor;
        ForeColor = TextColor;

        var layout = new TableLayoutPanel();
        layout.Dock = DockStyle.Fill;
        layout.Padding = new Padding(20, 12, 20, 20);
        layout.ColumnCount = 1;
        layout.RowCount = 8;
        layout.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100F));
        foreach (int height in new[] { 47, 44, 52, 45, 40, 184, 26 })
            layout.RowStyles.Add(new RowStyle(SizeType.Absolute, height));
        layout.RowStyles.Add(new RowStyle(SizeType.Percent, 100F));
        Controls.Add(layout);

        var title = new Label();
        title.Text = "Amber Robot Face";
        title.Font = new Font(Font, FontStyle.Bold);
        title.Dock = DockStyle.Fill;
        title.TextAlign = ContentAlignment.MiddleLeft;
        layout.Controls.Add(title, 0, 0);

        var connection = new TableLayoutPanel();
        connection.Dock = DockStyle.Fill;
        connection.Margin = Padding.Empty;
        connection.ColumnCount = 4;
        connection.RowCount = 1;
        connection.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, 86F));
        connection.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100F));
        connection.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, 98F));
        connection.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, 98F));
        layout.Controls.Add(connection, 0, 1);

        var portLabel = new Label();
        portLabel.Text = "시리얼 포트";
        portLabel.Dock = DockStyle.Fill;
        portLabel.TextAlign = ContentAlignment.MiddleLeft;
        connection.Controls.Add(portLabel, 0, 0);
        ports.DropDownStyle = ComboBoxStyle.DropDownList;
        ports.AccessibleName = "시리얼 포트";
        ports.Anchor = AnchorStyles.Left | AnchorStyles.Right;
        connection.Controls.Add(ports, 1, 0);
        connection.Controls.Add(refresh, 2, 0);
        connection.Controls.Add(connect, 3, 0);

        status.Dock = DockStyle.Fill;
        status.Margin = new Padding(3, 5, 3, 5);
        status.Padding = new Padding(12, 0, 12, 0);
        status.BackColor = PanelColor;
        status.TextAlign = ContentAlignment.MiddleLeft;
        status.Font = new Font(Font, FontStyle.Bold);
        layout.Controls.Add(status, 0, 2);

        var modes = new TableLayoutPanel();
        modes.Dock = DockStyle.Fill;
        modes.Margin = Padding.Empty;
        modes.ColumnCount = 5;
        modes.RowCount = 1;
        for (int column = 0; column < modes.ColumnCount; column++)
            modes.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100F / modes.ColumnCount));
        layout.Controls.Add(modes, 0, 3);
        login.BackColor = AmberColor;
        login.ForeColor = WindowColor;
        modes.Controls.Add(typing, 0, 0);
        modes.Controls.Add(login, 1, 0);
        modes.Controls.Add(loginFailure, 2, 0);
        modes.Controls.Add(logout, 3, 0);
        modes.Controls.Add(testAlert, 4, 0);

        BuildAnimationPanel(layout);

        var logLabel = new Label();
        logLabel.Text = "통신 기록 · 115200 baud";
        logLabel.Dock = DockStyle.Fill;
        logLabel.TextAlign = ContentAlignment.MiddleLeft;
        layout.Controls.Add(logLabel, 0, 6);

        log.AccessibleName = "통신 기록";
        log.Dock = DockStyle.Fill;
        log.Multiline = true;
        log.ReadOnly = true;
        log.ScrollBars = ScrollBars.Vertical;
        log.WordWrap = false;
        log.BackColor = PanelColor;
        log.ForeColor = TextColor;
        log.BorderStyle = BorderStyle.FixedSingle;
        layout.Controls.Add(log, 0, 7);

        refresh.Click += delegate { RefreshPorts(); };
        ports.SelectedIndexChanged += delegate { UpdateButtons(); };
        connect.Click += delegate
        {
            if (serial == null) OpenPort();
            else ClosePort("연결 끊김", TextColor);
        };
        typing.Click += delegate { SendMode(FaceMode.PasswordEntry, "typing"); };
        login.Click += delegate
        {
            SendMode(FaceMode.LoggedIn, supportsLoginResults ? "login success" : "login");
        };
        loginFailure.Click += delegate { SendMode(FaceMode.LoginFailed, "login fail"); };
        logout.Click += delegate { SendMode(FaceMode.LoggedOut, "logout"); };
        testAlert.Click += delegate { StartPreview(CompletionClip, "done"); };
        editNames.Click += delegate
        {
            editingNames = !editingNames;
            UpdateButtons();
        };
        receiver.Interval = 80;
        receiver.Tick += delegate
        {
            ReadPort();
            ForwardCompletionSignal();
        };
        FormClosed += delegate
        {
            ClosePort("연결 끊김", TextColor);
            receiver.Dispose();
            animationTips.Dispose();
        };

        LoadAnimationNames();
        SetStatus("연결 안 됨", TextColor);
        RefreshPorts();
    }

    private void BuildAnimationPanel(TableLayoutPanel layout)
    {
        var tools = new TableLayoutPanel();
        tools.Dock = DockStyle.Fill;
        tools.Margin = new Padding(0, 4, 0, 0);
        tools.ColumnCount = 2;
        tools.RowCount = 1;
        tools.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100F));
        tools.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, 106F));
        animationHeading.Dock = DockStyle.Fill;
        animationHeading.TextAlign = ContentAlignment.MiddleLeft;
        tools.Controls.Add(animationHeading, 0, 0);
        tools.Controls.Add(editNames, 1, 0);
        layout.Controls.Add(tools, 0, 4);

        var scroll = new Panel();
        scroll.Dock = DockStyle.Fill;
        scroll.Margin = Padding.Empty;
        scroll.AutoScroll = true;
        animationPanel.Dock = DockStyle.Top;
        animationPanel.AutoSize = true;
        animationPanel.AutoSizeMode = AutoSizeMode.GrowAndShrink;
        animationPanel.ColumnCount = 4;
        for (int column = 0; column < animationPanel.ColumnCount; column++)
            animationPanel.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100F / animationPanel.ColumnCount));
        scroll.Controls.Add(animationPanel);
        layout.Controls.Add(scroll, 0, 5);
    }

    private static Button MakeButton(string caption)
    {
        var button = new Button();
        button.Text = caption;
        button.Dock = DockStyle.Fill;
        button.FlatStyle = FlatStyle.Flat;
        button.FlatAppearance.BorderColor = Color.FromArgb(85, 90, 98);
        button.BackColor = PanelColor;
        button.ForeColor = TextColor;
        return button;
    }

    private void RefreshPorts()
    {
        string previous = ports.SelectedItem as string;
        string[] available = SerialPort.GetPortNames();
        Array.Sort(available, StringComparer.OrdinalIgnoreCase);
        ports.Items.Clear();
        ports.Items.AddRange(available);
        if (previous != null && ports.Items.Contains(previous))
            ports.SelectedItem = previous;
        else if (ports.Items.Contains("COM3"))
            ports.SelectedItem = "COM3";
        else if (ports.Items.Count > 0)
            ports.SelectedIndex = 0;
        SetStatus(ports.Items.Count == 0 ? "시리얼 포트를 찾을 수 없음" : "연결 안 됨", TextColor);
        UpdateButtons();
    }

    private void OpenPort()
    {
        string portName = ports.SelectedItem as string;
        if (portName == null) return;

        var connection = new SerialPort(portName, 115200, Parity.None, 8, StopBits.One);
        connection.Encoding = Encoding.ASCII;
        connection.Handshake = Handshake.None;
        connection.NewLine = "\n";
        connection.WriteTimeout = 500;
        // Asserting DTR resets an Uno and makes it emit its initial state.
        connection.DtrEnable = true;
        try
        {
            connection.Open();
        }
        catch (UnauthorizedAccessException ex)
        {
            connection.Dispose();
            SetStatus("포트 사용 중 · 다른 앱의 시리얼 모니터를 닫아 주세요", AmberColor);
            WriteLog(ex.Message);
            return;
        }
        catch (Exception ex)
        {
            connection.Dispose();
            SetStatus("연결 실패", AmberColor);
            WriteLog(ex.Message);
            return;
        }

        serial = connection;
        confirmedMode = null;
        waitingForBoot = true;
        DateTime openedAt = DateTime.UtcNow;
        // The Uno bootloader can still be running after an earlier buffered status arrives.
        bootReadyAt = openedAt.AddSeconds(3);
        deadline = openedAt.AddSeconds(5);
        SetStatus("보드 초기 응답 대기 중…", AmberColor);
        WriteLog("연결 " + portName + " · 115200 baud");
        ListenForCompletion();
        UpdateButtons();
        receiver.Start();
    }

    private void ClosePort(string message, Color color)
    {
        receiver.Stop();
        completionPending = false;
        supportsLoginResults = false;
        if (completionSignal != null)
        {
            completionSignal.Dispose();
            completionSignal = null;
        }
        SerialPort connection = serial;
        serial = null;
        confirmedMode = null;
        waitingForBoot = false;
        pendingMode = null;
        previewClip = 0;
        previewStarted = false;
        ClearAnimationButtons();
        receiveLine.Clear();

        if (connection != null)
        {
            try { connection.Dispose(); }
            catch (Exception ex) { WriteLog(ex.Message); }
            WriteLog("연결 종료 " + connection.PortName);
        }
        SetStatus(message, color);
        UpdateButtons();
    }

    private void SendMode(FaceMode requestedMode, string command)
    {
        if (serial == null || waitingForBoot || pendingMode.HasValue) return;

        if (!TrySendCommand(command)) return;

        if (confirmedMode == requestedMode)
        {
            WriteLog("보드가 마지막으로 확인한 상태와 같아 응답이 생략될 수 있습니다.");
            return;
        }
        pendingMode = requestedMode;
        deadline = DateTime.UtcNow.AddSeconds(5);
        SetStatus("보드 응답 대기 중…", AmberColor);
        UpdateButtons();
    }

    private void AnimationClicked(object sender, EventArgs args)
    {
        int clip = (int)((Button)sender).Tag;
        if (editingNames)
        {
            if (clip != 0) RenameAnimation(clip);
            return;
        }

        if (clip == 0) clip = random.Next(1, animationButtons.Count);
        StartPreview(clip, "play " + clip);
    }

    private void ListenForCompletion()
    {
        try
        {
            bool created;
            var signal = new EventWaitHandle(false, EventResetMode.AutoReset, CompletionEvent, out created);
            if (created) completionSignal = signal;
            else
            {
                signal.Dispose();
                WriteLog("다른 창이 완료 신호를 수신 중입니다.");
            }
        }
        catch (UnauthorizedAccessException ex)
        {
            WriteLog("완료 신호 수신 실패 · " + ex.Message);
        }
    }

    private void ForwardCompletionSignal()
    {
        if (completionSignal == null) return;
        if (completionSignal.WaitOne(0)) completionPending = true;
        if (!completionPending || !testAlert.Enabled) return;

        completionPending = false;
        WriteLog("외부 작업 완료 신호 수신");
        StartPreview(CompletionClip, "done");
    }

    private void StartPreview(int clip, string command)
    {
        if (!TrySendCommand(command)) return;

        previewClip = clip;
        previewStarted = false;
        previewDeadline = DateTime.UtcNow.AddSeconds(5);
        UpdateButtons();
    }

    private bool TrySendCommand(string command)
    {
        if (serial == null) return false;
        try
        {
            serial.WriteLine(command);
            WriteLog("TX  " + command);
            return true;
        }
        catch (Exception ex)
        {
            WriteLog(ex.Message);
            ClosePort("전송 실패 · 연결을 확인해 주세요", AmberColor);
            return false;
        }
    }

    private void ReadPort()
    {
        if (serial == null) return;

        try
        {
            foreach (char character in serial.ReadExisting())
            {
                if (character == '\n')
                {
                    string response = receiveLine.ToString().Trim();
                    receiveLine.Clear();
                    if (response.Length > 0) AcceptResponse(response);
                }
                else
                {
                    if (receiveLine.Length >= 512) receiveLine.Clear();
                    receiveLine.Append(character);
                }
            }
        }
        catch (Exception ex)
        {
            WriteLog(ex.Message);
            ClosePort("연결 끊김 · USB 연결을 확인해 주세요", AmberColor);
            return;
        }

        DateTime now = DateTime.UtcNow;
        if (waitingForBoot && now >= bootReadyAt && (confirmedMode.HasValue || now >= deadline))
        {
            waitingForBoot = false;
            if (confirmedMode.HasValue) ShowConfirmedState();
            else ShowUnknownState();
            TrySendCommand("clips");
        }
        if (pendingMode.HasValue && now >= deadline)
        {
            pendingMode = null;
            confirmedMode = null;
            ShowUnknownState();
        }
        if (previewClip != 0 && now >= previewDeadline)
        {
            WriteLog("애니메이션 재생 응답 시간 초과");
            EndPreview();
        }
    }

    private void AcceptResponse(string response)
    {
        WriteLog("RX  " + response);
        switch (response)
        {
            case "Sleeping": confirmedMode = FaceMode.Sleeping; break;
            case "PasswordEntry": confirmedMode = FaceMode.PasswordEntry; break;
            case "Login_Failed": confirmedMode = FaceMode.LoginFailed; break;
            case "Login_Idle": confirmedMode = FaceMode.LoggedIn; break;
            case "LoginResults":
                supportsLoginResults = true;
                UpdateButtons();
                return;
            case "Logout_Idle": confirmedMode = FaceMode.LoggedOut; break;
            default:
                AcceptAnimationResponse(response);
                return;
        }

        if (waitingForBoot || (pendingMode.HasValue && pendingMode != confirmedMode))
            return;

        pendingMode = null;
        ShowConfirmedState();
    }

    private void AcceptAnimationResponse(string response)
    {
        if (response == "Error invalid clip" && previewClip != 0)
        {
            EndPreview();
            return;
        }

        int separator = response.IndexOf(' ');
        int value;
        if (separator < 0 || !int.TryParse(response.Substring(separator + 1), out value)
            || value < 1 || value > 255) return;

        switch (response.Substring(0, separator))
        {
            case "Clips":
                LoadAnimations(value);
                break;
            case "Queued":
                if (value == previewClip)
                    previewDeadline = DateTime.UtcNow.AddSeconds(15);
                break;
            case "Playing":
                if (value == previewClip)
                {
                    previewStarted = true;
                    previewDeadline = DateTime.UtcNow.AddSeconds(15);
                    UpdateButtons();
                }
                break;
            case "Played":
            case "Cancelled":
                if (value == previewClip) EndPreview();
                break;
        }
    }

    private void LoadAnimations(int count)
    {
        if (animationButtons.Count == count + 1) return;

        animationPanel.SuspendLayout();
        ClearAnimationButtons();
        int columns = animationPanel.ColumnCount;
        animationPanel.RowCount = (count + columns) / columns;
        for (int row = 0; row < animationPanel.RowCount; row++)
            animationPanel.RowStyles.Add(new RowStyle(SizeType.Absolute, 44F));

        for (int position = 0; position <= count; position++)
        {
            int clip = position == count ? 0 : position + 1;
            var button = MakeButton("");
            button.Tag = clip;
            button.TabIndex = position;
            button.TextAlign = ContentAlignment.MiddleLeft;
            button.Padding = new Padding(8, 0, 6, 0);
            button.AutoEllipsis = true;
            button.Click += AnimationClicked;
            animationButtons.Add(clip, button);
            animationPanel.Controls.Add(button, position % columns, position / columns);
        }
        animationPanel.ResumeLayout();
        UpdateButtons();
    }

    private void ClearAnimationButtons()
    {
        editingNames = false;
        animationTips.RemoveAll();
        foreach (Button button in animationButtons.Values)
            button.Dispose();
        animationButtons.Clear();
        animationPanel.RowStyles.Clear();
        animationPanel.RowCount = 0;
    }

    private static string DefaultAnimationName(int clip)
    {
        return clip <= DefaultAnimationNames.Length
            ? DefaultAnimationNames[clip - 1]
            : "애니메이션 " + clip;
    }

    private string AnimationName(int clip)
    {
        string custom;
        return animationNames.TryGetValue(clip, out custom) ? custom : DefaultAnimationName(clip);
    }

    private void RenameAnimation(int clip)
    {
        string current = AnimationName(clip);
        using (var editor = new Form())
        {
            editor.Text = "애니메이션 " + clip + " 이름 변경";
            editor.StartPosition = FormStartPosition.CenterParent;
            editor.FormBorderStyle = FormBorderStyle.FixedDialog;
            editor.MinimizeBox = false;
            editor.MaximizeBox = false;
            editor.ShowInTaskbar = false;
            editor.ClientSize = new Size(380, 122);
            editor.Font = Font;
            editor.BackColor = WindowColor;
            editor.ForeColor = TextColor;

            var name = new TextBox();
            name.Text = current;
            name.MaxLength = MaxAnimationNameLength;
            name.AccessibleName = "애니메이션 이름";
            name.SetBounds(16, 20, 348, 27);
            editor.Controls.Add(name);

            var save = MakeButton("저장");
            save.Dock = DockStyle.None;
            save.SetBounds(182, 66, 88, 36);
            save.DialogResult = DialogResult.OK;
            save.BackColor = AmberColor;
            save.ForeColor = WindowColor;
            editor.Controls.Add(save);

            var cancel = MakeButton("취소");
            cancel.Dock = DockStyle.None;
            cancel.SetBounds(276, 66, 88, 36);
            cancel.DialogResult = DialogResult.Cancel;
            editor.Controls.Add(cancel);
            editor.AcceptButton = save;
            editor.CancelButton = cancel;
            name.TextChanged += delegate { save.Enabled = !string.IsNullOrWhiteSpace(name.Text); };
            editor.Shown += delegate { name.Focus(); name.SelectAll(); };

            if (editor.ShowDialog(this) != DialogResult.OK) return;
            string updated = name.Text.Replace('\r', ' ').Replace('\n', ' ').Trim();
            if (updated.Length == 0 || updated == current) return;

            var names = new Dictionary<int, string>(animationNames);
            if (updated == DefaultAnimationName(clip)) names.Remove(clip);
            else names[clip] = updated;
            try
            {
                SaveAnimationNames(names);
                animationNames = names;
                UpdateButtons();
            }
            catch (IOException ex)
            {
                ShowNameSaveError(ex);
            }
            catch (UnauthorizedAccessException ex)
            {
                ShowNameSaveError(ex);
            }
        }
    }

    private void LoadAnimationNames()
    {
        if (!File.Exists(NamesPath)) return;
        try
        {
            foreach (string line in File.ReadLines(NamesPath, Encoding.UTF8))
            {
                int tab = line.IndexOf('\t');
                int clip;
                if (tab <= 0 || !int.TryParse(line.Substring(0, tab), out clip) || clip < 1 || clip > 255)
                    continue;

                string name = line.Substring(tab + 1).Trim();
                if (name.Length > 0 && name.Length <= MaxAnimationNameLength)
                    animationNames[clip] = name;
            }
        }
        catch (IOException ex) { WriteLog("이름 읽기 실패 · " + ex.Message); }
        catch (UnauthorizedAccessException ex) { WriteLog("이름 읽기 실패 · " + ex.Message); }
    }

    private static void SaveAnimationNames(Dictionary<int, string> names)
    {
        string directory = Path.GetDirectoryName(NamesPath);
        Directory.CreateDirectory(directory);
        string temporary = Path.Combine(directory, Path.GetRandomFileName());
        try
        {
            var lines = new List<string>(names.Count);
            foreach (var entry in names)
                lines.Add(entry.Key + "\t" + entry.Value);
            File.WriteAllLines(temporary, lines, Encoding.UTF8);
            if (File.Exists(NamesPath)) File.Replace(temporary, NamesPath, null);
            else File.Move(temporary, NamesPath);
        }
        finally
        {
            if (File.Exists(temporary)) File.Delete(temporary);
        }
    }

    private void ShowNameSaveError(Exception error)
    {
        WriteLog("이름 저장 실패 · " + error.Message);
        MessageBox.Show(this, "애니메이션 이름을 저장하지 못했습니다.", Text,
            MessageBoxButtons.OK, MessageBoxIcon.Warning);
    }

    private void EndPreview()
    {
        previewClip = 0;
        previewStarted = false;
        UpdateButtons();
    }

    private void ShowUnknownState()
    {
        SetStatus("보드 응답 없음 · 상태 미확인", AmberColor);
        WriteLog("보드 상태 응답 시간 초과");
        UpdateButtons();
    }

    private void ShowConfirmedState()
    {
        string label;
        Color color = TextColor;
        switch (confirmedMode.Value)
        {
            case FaceMode.Sleeping: label = "로그인 전 · 잠든 상태"; break;
            case FaceMode.PasswordEntry: label = "로그인 전 · 입력 대기"; break;
            case FaceMode.LoginFailed: label = "로그인 실패 · 다시 입력"; color = FailureColor; break;
            case FaceMode.LoggedIn: label = "로그인됨"; color = GreenColor; break;
            default: label = "로그아웃됨"; break;
        }
        SetStatus(label, color);
        UpdateButtons();
    }

    private void UpdateButtons()
    {
        bool connected = serial != null;
        ports.Enabled = !connected;
        refresh.Enabled = !connected;
        connect.Enabled = connected || ports.SelectedIndex >= 0;
        connect.Text = connected ? "연결 끊기" : "연결";
        bool ready = connected && !waitingForBoot && !pendingMode.HasValue;
        bool canLogIn = ready && confirmedMode != FaceMode.LoggedIn;
        login.Enabled = canLogIn;
        loginFailure.Enabled = canLogIn && supportsLoginResults;
        logout.Enabled = ready;
        typing.Enabled = canLogIn && animationButtons.ContainsKey(14)
            && confirmedMode != FaceMode.PasswordEntry;
        typing.Text = confirmedMode == FaceMode.LoginFailed ? "다시 입력" : "입력 시작";
        bool canChooseClip = ready && animationButtons.Count > 0 && previewClip == 0;
        editNames.Enabled = canChooseClip;
        testAlert.Enabled = canChooseClip && !editingNames;
        editNames.Text = editingNames ? "편집 완료" : "이름 편집";
        animationHeading.Text = editingNames ? "이름을 바꿀 애니메이션을 선택하세요" : "애니메이션";

        foreach (var entry in animationButtons)
        {
            int clip = entry.Key;
            Button button = entry.Value;
            string title = clip == 0 ? "무작위" : clip + " · " + AnimationName(clip);
            button.Text = clip != 0 && clip == previewClip
                ? title + (previewStarted ? " · 재생 중" : " · 대기 중")
                : title;
            button.Enabled = canChooseClip && (clip != 0 || !editingNames);
            animationTips.SetToolTip(button, button.Text);
        }
    }

    private void SetStatus(string message, Color color)
    {
        status.Text = message;
        status.ForeColor = color;
    }

    private void WriteLog(string message)
    {
        if (log.TextLength > 24000) log.Clear();
        log.AppendText(DateTime.Now.ToString("HH:mm:ss") + "  " + message + Environment.NewLine);
    }
}
