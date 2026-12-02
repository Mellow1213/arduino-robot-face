using System;
using System.Drawing;
using System.IO.Ports;
using System.Text;
using System.Windows.Forms;

internal sealed class FaceTester : Form
{
    private static readonly Color WindowColor = Color.FromArgb(24, 27, 31);
    private static readonly Color PanelColor = Color.FromArgb(36, 41, 47);
    private static readonly Color TextColor = Color.FromArgb(238, 242, 245);
    private static readonly Color AmberColor = Color.FromArgb(255, 186, 92);
    private static readonly Color GreenColor = Color.FromArgb(134, 226, 171);

    private readonly ComboBox ports = new ComboBox();
    private readonly Button refresh = MakeButton("새로 고침");
    private readonly Button connect = MakeButton("연결");
    private readonly Button login = MakeButton("로그인");
    private readonly Button logout = MakeButton("로그아웃");
    private readonly ComboBox animations = new ComboBox();
    private readonly Button play = MakeButton("재생");
    private readonly Random random = new Random();
    private readonly Label status = new Label();
    private readonly TextBox log = new TextBox();
    private readonly Timer receiver = new Timer();
    private readonly StringBuilder receiveLine = new StringBuilder();

    private SerialPort serial;
    private bool? confirmedLogin;
    private bool waitingForBoot;
    private bool? pendingLogin;
    private DateTime bootReadyAt;
    private DateTime deadline;
    private int previewClip;
    private DateTime previewDeadline;

    [STAThread]
    private static void Main()
    {
        Application.EnableVisualStyles();
        Application.SetCompatibleTextRenderingDefault(false);
        Application.Run(new FaceTester());
    }

    private FaceTester()
    {
        Text = "Amber Robot Face";
        StartPosition = FormStartPosition.CenterScreen;
        ClientSize = new Size(545, 440);
        MinimumSize = new Size(490, 420);
        AutoScaleMode = AutoScaleMode.Dpi;
        Font = new Font("Malgun Gothic", 10F);
        BackColor = WindowColor;
        ForeColor = TextColor;

        var layout = new TableLayoutPanel();
        layout.Dock = DockStyle.Fill;
        layout.Padding = new Padding(20, 12, 20, 20);
        layout.ColumnCount = 1;
        layout.RowCount = 7;
        layout.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100F));
        foreach (int height in new[] { 50, 48, 56, 49, 51, 26 })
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
        modes.ColumnCount = 2;
        modes.RowCount = 1;
        modes.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 50F));
        modes.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 50F));
        layout.Controls.Add(modes, 0, 3);
        login.BackColor = AmberColor;
        login.ForeColor = WindowColor;
        modes.Controls.Add(login, 0, 0);
        modes.Controls.Add(logout, 1, 0);

        var preview = new TableLayoutPanel();
        preview.Dock = DockStyle.Fill;
        preview.Margin = new Padding(0, 5, 0, 1);
        preview.ColumnCount = 3;
        preview.RowCount = 1;
        preview.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, 86F));
        preview.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100F));
        preview.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, 112F));
        layout.Controls.Add(preview, 0, 4);

        var animationLabel = new Label();
        animationLabel.Text = "애니메이션";
        animationLabel.Dock = DockStyle.Fill;
        animationLabel.TextAlign = ContentAlignment.MiddleLeft;
        preview.Controls.Add(animationLabel, 0, 0);
        animations.DropDownStyle = ComboBoxStyle.DropDownList;
        animations.AccessibleName = "애니메이션";
        animations.Anchor = AnchorStyles.Left | AnchorStyles.Right;
        preview.Controls.Add(animations, 1, 0);
        preview.Controls.Add(play, 2, 0);

        var logLabel = new Label();
        logLabel.Text = "통신 기록 · 115200 baud";
        logLabel.Dock = DockStyle.Fill;
        logLabel.TextAlign = ContentAlignment.MiddleLeft;
        layout.Controls.Add(logLabel, 0, 5);

        log.AccessibleName = "통신 기록";
        log.Dock = DockStyle.Fill;
        log.Multiline = true;
        log.ReadOnly = true;
        log.ScrollBars = ScrollBars.Vertical;
        log.WordWrap = false;
        log.BackColor = PanelColor;
        log.ForeColor = TextColor;
        log.BorderStyle = BorderStyle.FixedSingle;
        layout.Controls.Add(log, 0, 6);

        refresh.Click += delegate { RefreshPorts(); };
        ports.SelectedIndexChanged += delegate { UpdateButtons(); };
        connect.Click += delegate
        {
            if (serial == null) OpenPort();
            else ClosePort("연결 끊김", TextColor);
        };
        login.Click += delegate { SendMode(true); };
        logout.Click += delegate { SendMode(false); };
        play.Click += delegate { SendPreview(); };
        animations.SelectedIndexChanged += delegate { UpdateButtons(); };
        receiver.Interval = 80;
        receiver.Tick += delegate { ReadPort(); };
        FormClosed += delegate
        {
            ClosePort("연결 끊김", TextColor);
            receiver.Dispose();
        };

        SetStatus("연결 안 됨", TextColor);
        RefreshPorts();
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
        confirmedLogin = null;
        waitingForBoot = true;
        DateTime openedAt = DateTime.UtcNow;
        // The Uno bootloader can still be running after an earlier buffered status arrives.
        bootReadyAt = openedAt.AddSeconds(3);
        deadline = openedAt.AddSeconds(5);
        SetStatus("보드 초기 응답 대기 중…", AmberColor);
        WriteLog("연결 " + portName + " · 115200 baud");
        UpdateButtons();
        receiver.Start();
    }

    private void ClosePort(string message, Color color)
    {
        receiver.Stop();
        SerialPort connection = serial;
        serial = null;
        confirmedLogin = null;
        waitingForBoot = false;
        pendingLogin = null;
        previewClip = 0;
        play.Text = "재생";
        animations.Items.Clear();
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

    private void SendMode(bool requestedLogin)
    {
        if (serial == null || waitingForBoot || pendingLogin.HasValue) return;

        if (!TrySendCommand(requestedLogin ? "login" : "logout")) return;

        if (confirmedLogin == requestedLogin)
        {
            WriteLog("보드가 마지막으로 확인한 상태와 같아 응답이 생략될 수 있습니다.");
            return;
        }
        pendingLogin = requestedLogin;
        deadline = DateTime.UtcNow.AddSeconds(5);
        SetStatus("보드 응답 대기 중…", AmberColor);
        UpdateButtons();
    }

    private void SendPreview()
    {
        if (!play.Enabled) return;

        int choice = animations.SelectedIndex;
        int clip = choice == 0 ? random.Next(1, animations.Items.Count) : choice;
        if (!TrySendCommand("play " + clip)) return;

        previewClip = clip;
        previewDeadline = DateTime.UtcNow.AddSeconds(5);
        play.Text = "재생 대기…";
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
        if (waitingForBoot && now >= bootReadyAt && (confirmedLogin.HasValue || now >= deadline))
        {
            waitingForBoot = false;
            if (confirmedLogin.HasValue) ShowConfirmedState();
            else ShowUnknownState();
            TrySendCommand("clips");
        }
        if (pendingLogin.HasValue && now >= deadline)
        {
            pendingLogin = null;
            confirmedLogin = null;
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
        if (response == "Login_Idle") confirmedLogin = true;
        else if (response == "Logout_Idle") confirmedLogin = false;
        else
        {
            AcceptAnimationResponse(response);
            return;
        }

        if (waitingForBoot || (pendingLogin.HasValue && pendingLogin != confirmedLogin))
            return;

        pendingLogin = null;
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
            case "Playing":
                if (value == previewClip)
                {
                    play.Text = "재생 중…";
                    previewDeadline = DateTime.UtcNow.AddSeconds(15);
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
        string[] labels = { "눈 깜빡임", "왼쪽 보기", "오른쪽 보기" };
        animations.Items.Clear();
        animations.Items.Add("무작위");
        for (int clip = 1; clip <= count; clip++)
        {
            string label = clip <= labels.Length ? labels[clip - 1] : "로그인 애니메이션 " + (clip - labels.Length);
            animations.Items.Add(clip + " · " + label);
        }
        animations.SelectedIndex = 1;
        UpdateButtons();
    }

    private void EndPreview()
    {
        previewClip = 0;
        play.Text = "재생";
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
        SetStatus(confirmedLogin.Value ? "로그인됨" : "로그아웃됨",
            confirmedLogin.Value ? GreenColor : TextColor);
        UpdateButtons();
    }

    private void UpdateButtons()
    {
        bool connected = serial != null;
        ports.Enabled = !connected;
        refresh.Enabled = !connected;
        connect.Enabled = connected || ports.SelectedIndex >= 0;
        connect.Text = connected ? "연결 끊기" : "연결";
        bool ready = connected && !waitingForBoot && !pendingLogin.HasValue;
        login.Enabled = logout.Enabled = ready;
        animations.Enabled = ready && animations.Items.Count > 1 && previewClip == 0;
        play.Enabled = animations.Enabled && animations.SelectedIndex >= 0;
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
