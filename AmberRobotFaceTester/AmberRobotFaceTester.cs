using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Drawing2D;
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
    private static readonly Color SelectionBorderColor = Color.FromArgb(165, 180, 195);
    private static readonly Color SelectionFillColor = Color.FromArgb(53, 65, 78);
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
        "로그인 인사", "첫 로그인 인사", "눈 뜨기", "화난 표정", "로그아웃 인사", "잠들기"
    };
    private static readonly string[] GamePoseNames =
    {
        "기본 표정", "반응속도 · 대기", "반응속도 · GO!",
        "암산 · 숫자 표시", "암산 · 답 입력",
        "충전 · 0/10", "충전 · 5/10", "충전 · 10/10", "성공", "실패"
    };

    private enum FaceMode { Sleeping, PasswordEntry, LoggedIn, LoginFailed, LoggedOut }
    private enum PlaybackKind { Unreported, BasePose, Idle, Transition, Preview, Game }
    private enum PoseArt { Sleeping, Smile, Neutral }

    private sealed class StateDefinition
    {
        public readonly FaceMode Mode;
        public readonly string Title;
        public readonly string Pose;
        public readonly string IdleRule;
        public readonly PoseArt Art;
        public readonly Rectangle Bounds;
        public readonly int[] IdleClips;

        public StateDefinition(FaceMode mode, string title, string pose, string idleRule,
            PoseArt art, Rectangle bounds, params int[] idleClips)
        {
            Mode = mode;
            Title = title;
            Pose = pose;
            IdleRule = idleRule;
            Art = art;
            Bounds = bounds;
            IdleClips = idleClips;
        }
    }

    private sealed class TransitionDefinition
    {
        public readonly FaceMode From;
        public readonly FaceMode To;
        public readonly string Title;
        public readonly string Command;
        public readonly int Clip;
        public readonly Rectangle LabelBounds;
        public readonly Point[] Route;

        public TransitionDefinition(FaceMode from, FaceMode to, string title, string command,
            int clip, Rectangle labelBounds, params Point[] route)
        {
            From = from;
            To = to;
            Title = title;
            Command = command;
            Clip = clip;
            LabelBounds = labelBounds;
            Route = route;
        }
    }

    private sealed class IdleChoice
    {
        public readonly int Clip;
        private readonly string label;

        public IdleChoice(int clip, string label)
        {
            Clip = clip;
            this.label = label;
        }

        public override string ToString() { return label; }
    }

    private static readonly StateDefinition[] States =
    {
        new StateDefinition(FaceMode.Sleeping, "잠든 입력 대기", "닫힌 눈", "입력이 시작되면 눈을 뜹니다.",
            PoseArt.Sleeping, new Rectangle(16, 112, 158, 62)),
        new StateDefinition(FaceMode.PasswordEntry, "입력 대기", "무표정", "입력 없이 5초가 지나면 잠듭니다. 로그아웃 뒤에는 작별 인사가 끝나면 시간을 셉니다.",
            PoseArt.Neutral, new Rectangle(294, 112, 164, 62), 1, 2, 3),
        new StateDefinition(FaceMode.LoggedIn, "로그인 후 대기", "기본 미소", "6초 대기 후 여덟 동작 중 하나를 무작위로 재생합니다.",
            PoseArt.Smile, new Rectangle(568, 112, 168, 62), 4, 5, 6, 7, 8, 9, 10, 11)
    };

    private static StateDefinition StateForMode(FaceMode? mode)
    {
        if (!mode.HasValue) return null;
        // These board replies share the same neutral input node.
        if (mode == FaceMode.LoginFailed || mode == FaceMode.LoggedOut)
            return States[(int)FaceMode.PasswordEntry];
        return States[(int)mode.Value];
    }

    private static readonly TransitionDefinition[] Transitions =
    {
        new TransitionDefinition(FaceMode.Sleeping, FaceMode.PasswordEntry, "입력 시작", "typing", 14,
            new Rectangle(187, 131, 93, 24), new Point(174, 143), new Point(294, 143)),
        new TransitionDefinition(FaceMode.PasswordEntry, FaceMode.LoggedIn, "로그인 성공", "login", 12,
            new Rectangle(468, 120, 90, 24), new Point(458, 132), new Point(568, 132)),
        new TransitionDefinition(FaceMode.PasswordEntry, FaceMode.LoginFailed, "로그인 실패", "login fail", 15,
            new Rectangle(306, 234, 105, 24), new Point(327, 174), new Point(327, 246),
            new Point(390, 246), new Point(390, 174)),
        new TransitionDefinition(FaceMode.LoggedIn, FaceMode.LoggedOut, "로그아웃", "logout", 16,
            new Rectangle(471, 150, 84, 24), new Point(568, 162), new Point(458, 162)),
        new TransitionDefinition(FaceMode.PasswordEntry, FaceMode.Sleeping, "5초 후 잠들기", null, 0,
            new Rectangle(136, 199, 126, 24), new Point(308, 174), new Point(308, 211),
            new Point(88, 211), new Point(88, 174))
    };

    private readonly ComboBox ports = new ComboBox();
    private readonly Button refresh = MakeButton("새로 고침");
    private readonly Button connect = MakeButton("연결");
    private readonly Button testAlert = MakeButton("완료 알림 테스트");
    private readonly ComboBox gamePorts = new ComboBox();
    private readonly Button gameConnect = MakeButton("게임 연결");
    private readonly ComboBox gamePoses = new ComboBox();
    private readonly Button gamePreview = MakeButton("표정 시험");
    private readonly Label gameStatus = new Label();
    private readonly AnimatorSurface graph = new AnimatorSurface();
    private readonly Label inspectorType = new Label();
    private readonly Label inspectorTitle = new Label();
    private readonly Label inspectorSummary = new Label();
    private readonly Label inspectorMotion = new Label();
    private readonly Label inspectorHint = new Label();
    private readonly ComboBox idleMotions = new ComboBox();
    private readonly TableLayoutPanel inspectorActions = new TableLayoutPanel();
    private readonly Button runTransition = MakeButton("전환 실행");
    private readonly Button preview = MakeButton("미리보기");
    private readonly Button rename = MakeButton("이름 편집");
    private Dictionary<int, string> animationNames = new Dictionary<int, string>();
    private readonly Random random = new Random();
    private readonly Label status = new Label();
    private readonly Label livePlaybackLabel = new Label();
    private readonly TextBox log = new TextBox();
    private readonly Timer receiver = new Timer();
    private readonly StringBuilder receiveLine = new StringBuilder();
    private StateDefinition selectedState = States[(int)FaceMode.Sleeping];
    private TransitionDefinition selectedTransition;

    private SerialPort serial;
    private SerialPort gameSerial;
    private readonly StringBuilder gameLine = new StringBuilder();
    private bool discardGameLine;
    private bool requestedGamePose;
    private DateTime gameHandshakeAt;
    private int lastGamePose = -1;
    private EventWaitHandle completionSignal;
    private bool completionPending;
    private bool supportsLoginResults;
    private bool supportsGamePoses;
    private FaceMode? confirmedMode;
    private PlaybackKind livePlayback;
    private int liveClip;
    private bool waitingForBoot;
    private FaceMode? pendingMode;
    private DateTime bootReadyAt;
    private DateTime deadline;
    private int clipCount;
    private int previewClip;
    private DateTime previewDeadline;
    private bool previewStarted;
    private bool renamingAnimation;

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
        ClientSize = new Size(1100, 690);
        MinimumSize = new Size(970, 650);
        AutoScaleMode = AutoScaleMode.Dpi;
        Font = new Font("Malgun Gothic", 10F);
        BackColor = WindowColor;
        ForeColor = TextColor;

        var layout = new TableLayoutPanel();
        layout.Dock = DockStyle.Fill;
        layout.Padding = new Padding(18, 12, 18, 16);
        layout.ColumnCount = 1;
        layout.RowCount = 7;
        layout.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100F));
        layout.RowStyles.Add(new RowStyle(SizeType.Absolute, 49F));
        layout.RowStyles.Add(new RowStyle(SizeType.Absolute, 45F));
        layout.RowStyles.Add(new RowStyle(SizeType.Absolute, 45F));
        layout.RowStyles.Add(new RowStyle(SizeType.Absolute, 30F));
        layout.RowStyles.Add(new RowStyle(SizeType.Percent, 100F));
        layout.RowStyles.Add(new RowStyle(SizeType.Absolute, 30F));
        layout.RowStyles.Add(new RowStyle(SizeType.Absolute, 122F));
        Controls.Add(layout);

        var title = new Label();
        SetLabelStyle(title, 19F, FontStyle.Bold, TextColor);
        title.Text = "Amber Robot Face";
        layout.Controls.Add(title, 0, 0);

        BuildConnectionBar(layout);
        BuildGameBar(layout);

        var graphHeader = new TableLayoutPanel();
        graphHeader.Dock = DockStyle.Fill;
        graphHeader.Margin = Padding.Empty;
        graphHeader.ColumnCount = 2;
        graphHeader.RowCount = 1;
        graphHeader.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, 98F));
        graphHeader.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100F));
        var graphTitle = new Label();
        SetLabelStyle(graphTitle, 10F, FontStyle.Bold, TextColor);
        graphTitle.Text = "상태 그래프";
        graphHeader.Controls.Add(graphTitle, 0, 0);

        SetLabelStyle(livePlaybackLabel, 9F, FontStyle.Bold, TextColor);
        livePlaybackLabel.AccessibleName = "보드의 현재 애니메이션";
        livePlaybackLabel.AutoEllipsis = true;
        livePlaybackLabel.BackColor = PanelColor;
        livePlaybackLabel.Margin = new Padding(0, 2, 0, 4);
        livePlaybackLabel.Padding = new Padding(9, 0, 6, 0);
        graphHeader.Controls.Add(livePlaybackLabel, 1, 0);
        layout.Controls.Add(graphHeader, 0, 3);

        var workspace = new TableLayoutPanel();
        workspace.Dock = DockStyle.Fill;
        workspace.Margin = Padding.Empty;
        workspace.ColumnCount = 2;
        workspace.RowCount = 1;
        workspace.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100F));
        workspace.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, 266F));
        layout.Controls.Add(workspace, 0, 4);
        graph.Dock = DockStyle.Fill;
        graph.Margin = new Padding(0, 0, 10, 0);
        workspace.Controls.Add(graph, 0, 0);
        workspace.Controls.Add(BuildInspector(), 1, 0);

        var logLabel = new Label();
        SetLabelStyle(logLabel, 9F, FontStyle.Regular, Color.FromArgb(176, 185, 195));
        logLabel.Text = "통신 기록 · 115200 baud";
        layout.Controls.Add(logLabel, 0, 5);
        log.AccessibleName = "통신 기록";
        log.Dock = DockStyle.Fill;
        log.Margin = Padding.Empty;
        log.Multiline = true;
        log.ReadOnly = true;
        log.ScrollBars = ScrollBars.Vertical;
        log.WordWrap = false;
        log.BackColor = PanelColor;
        log.ForeColor = TextColor;
        log.BorderStyle = BorderStyle.FixedSingle;
        layout.Controls.Add(log, 0, 6);

        refresh.Click += delegate
        {
            if (serial == null) RefreshPorts();
            else { RefreshGamePorts(); UpdateButtons(); }
        };
        ports.SelectedIndexChanged += delegate { RefreshGamePorts(); UpdateButtons(); };
        connect.Click += delegate
        {
            if (serial == null) OpenPort();
            else ClosePort("연결 끊김", TextColor);
        };
        testAlert.Click += delegate { StartPreview(CompletionClip, "done"); };
        gamePorts.SelectedIndexChanged += delegate { UpdateButtons(); };
        gameConnect.Click += delegate
        {
            if (gameSerial == null) OpenGamePort();
            else CloseGamePort(true);
        };
        gamePreview.Click += delegate { SendGamePose(gamePoses.SelectedIndex); };
        graph.StateSelected += SelectState;
        graph.TransitionSelected += SelectTransition;
        idleMotions.SelectedIndexChanged += delegate { UpdateButtons(); };
        runTransition.Click += delegate { RunSelectedTransition(); };
        preview.Click += delegate { PreviewSelection(); };
        rename.Click += delegate
        {
            int clip = SelectedClip();
            if (clip != 0) RenameAnimation(clip);
        };
        receiver.Interval = 80;
        receiver.Tick += delegate
        {
            ReadPort();
            ReadGamePort();
            ForwardCompletionSignal();
        };
        FormClosed += delegate
        {
            ClosePort("연결 끊김", TextColor);
            receiver.Dispose();
        };

        LoadAnimationNames();
        RefreshInspector();
        RefreshPorts();
    }

    private void BuildConnectionBar(TableLayoutPanel layout)
    {
        var bar = new TableLayoutPanel();
        bar.Dock = DockStyle.Fill;
        bar.Margin = Padding.Empty;
        bar.ColumnCount = 6;
        bar.RowCount = 1;
        bar.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100F));
        foreach (int width in new[] { 49, 92, 108, 106, 162 })
            bar.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, width));
        layout.Controls.Add(bar, 0, 1);

        SetLabelStyle(status, 10F, FontStyle.Bold, TextColor);
        status.BackColor = PanelColor;
        status.Padding = new Padding(10, 0, 5, 0);
        status.Margin = new Padding(0, 5, 12, 5);
        bar.Controls.Add(status, 0, 0);

        var portLabel = new Label();
        SetLabelStyle(portLabel, 9F, FontStyle.Regular, TextColor);
        portLabel.Text = "얼굴";
        bar.Controls.Add(portLabel, 1, 0);
        ports.DropDownStyle = ComboBoxStyle.DropDownList;
        ports.AccessibleName = "시리얼 포트";
        ports.Anchor = AnchorStyles.Left | AnchorStyles.Right;
        bar.Controls.Add(ports, 2, 0);
        bar.Controls.Add(refresh, 3, 0);
        bar.Controls.Add(connect, 4, 0);
        bar.Controls.Add(testAlert, 5, 0);
    }

    private void BuildGameBar(TableLayoutPanel layout)
    {
        var bar = new TableLayoutPanel();
        bar.Dock = DockStyle.Fill;
        bar.Margin = Padding.Empty;
        bar.ColumnCount = 7;
        foreach (int width in new[] { 70, 100, 116, 12, 200, 105 })
            bar.ColumnStyles.Add(new ColumnStyle(SizeType.Absolute, width));
        bar.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100F));
        layout.Controls.Add(bar, 0, 2);

        var label = new Label();
        SetLabelStyle(label, 9F, FontStyle.Regular, TextColor);
        label.Text = "게임 Uno";
        bar.Controls.Add(label, 0, 0);
        gamePorts.DropDownStyle = ComboBoxStyle.DropDownList;
        gamePorts.AccessibleName = "게임 Uno 시리얼 포트";
        gamePorts.Anchor = AnchorStyles.Left | AnchorStyles.Right;
        bar.Controls.Add(gamePorts, 1, 0);
        bar.Controls.Add(gameConnect, 2, 0);

        gamePoses.DropDownStyle = ComboBoxStyle.DropDownList;
        gamePoses.AccessibleName = "미리 볼 게임 표정";
        gamePoses.Anchor = AnchorStyles.Left | AnchorStyles.Right;
        gamePoses.Items.AddRange(GamePoseNames);
        gamePoses.SelectedIndex = 1;
        bar.Controls.Add(gamePoses, 4, 0);
        bar.Controls.Add(gamePreview, 5, 0);
        SetLabelStyle(gameStatus, 9F, FontStyle.Regular, TextColor);
        gameStatus.AutoEllipsis = true;
        gameStatus.Text = "게임 보드 연결 대기";
        bar.Controls.Add(gameStatus, 6, 0);
    }

    private Control BuildInspector()
    {
        var details = new TableLayoutPanel();
        details.Dock = DockStyle.Fill;
        details.Margin = Padding.Empty;
        details.Padding = new Padding(13, 10, 13, 10);
        details.BackColor = PanelColor;
        details.ColumnCount = 1;
        details.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 100F));
        details.RowCount = 8;
        foreach (int height in new[] { 25, 34, 39, 45, 34, 40, 38 })
            details.RowStyles.Add(new RowStyle(SizeType.Absolute, height));
        details.RowStyles.Add(new RowStyle(SizeType.Percent, 100F));

        SetLabelStyle(inspectorType, 9F, FontStyle.Bold, SelectionBorderColor);
        SetLabelStyle(inspectorTitle, 15F, FontStyle.Bold, TextColor);
        SetLabelStyle(inspectorSummary, 10F, FontStyle.Regular, TextColor);
        SetLabelStyle(inspectorMotion, 9F, FontStyle.Regular, Color.FromArgb(184, 193, 201));
        SetLabelStyle(inspectorHint, 9F, FontStyle.Regular, Color.FromArgb(184, 193, 201));
        inspectorHint.TextAlign = ContentAlignment.TopLeft;
        inspectorHint.Padding = new Padding(1, 4, 1, 0);
        details.Controls.Add(inspectorType, 0, 0);
        details.Controls.Add(inspectorTitle, 0, 1);
        details.Controls.Add(inspectorSummary, 0, 2);
        details.Controls.Add(inspectorMotion, 0, 3);

        idleMotions.DropDownStyle = ComboBoxStyle.DropDownList;
        idleMotions.AccessibleName = "대기 동작";
        idleMotions.Dock = DockStyle.Top;
        details.Controls.Add(idleMotions, 0, 4);

        inspectorActions.Dock = DockStyle.Fill;
        inspectorActions.Margin = Padding.Empty;
        inspectorActions.RowCount = 1;
        inspectorActions.ColumnCount = 2;
        inspectorActions.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 50F));
        inspectorActions.ColumnStyles.Add(new ColumnStyle(SizeType.Percent, 50F));
        runTransition.BackColor = SelectionFillColor;
        runTransition.FlatAppearance.BorderColor = SelectionBorderColor;
        inspectorActions.Controls.Add(runTransition, 0, 0);
        inspectorActions.Controls.Add(preview, 1, 0);
        details.Controls.Add(inspectorActions, 0, 5);
        details.Controls.Add(rename, 0, 6);
        details.Controls.Add(inspectorHint, 0, 7);
        return details;
    }

    private void SetLabelStyle(Label label, float size, FontStyle style, Color color)
    {
        label.Dock = DockStyle.Fill;
        label.Margin = Padding.Empty;
        label.Font = new Font(Font.FontFamily, size, style);
        label.ForeColor = color;
        label.TextAlign = ContentAlignment.MiddleLeft;
    }

    private sealed class ToolButton : Button
    {
        protected override void OnPaint(PaintEventArgs args)
        {
            args.Graphics.Clear(Enabled ? BackColor : PanelColor);
            using (var border = new Pen(Enabled ? FlatAppearance.BorderColor : Color.FromArgb(67, 76, 86)))
                args.Graphics.DrawRectangle(border, 0, 0, Width - 1, Height - 1);
            TextRenderer.DrawText(args.Graphics, Text, Font, Rectangle.Inflate(ClientRectangle, -3, -1),
                Enabled ? ForeColor : Color.FromArgb(137, 148, 160), TextFormatFlags.HorizontalCenter |
                TextFormatFlags.VerticalCenter | TextFormatFlags.EndEllipsis | TextFormatFlags.SingleLine |
                TextFormatFlags.NoPadding | TextFormatFlags.NoPrefix);
            if (Enabled && Focused && ShowFocusCues)
                ControlPaint.DrawFocusRectangle(args.Graphics, Rectangle.Inflate(ClientRectangle, -3, -3));
        }
    }

    private static Button MakeButton(string caption)
    {
        var button = new ToolButton();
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
        RefreshGamePorts();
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
        CloseGamePort(false);
        completionPending = false;
        supportsLoginResults = false;
        supportsGamePoses = false;
        if (completionSignal != null)
        {
            completionSignal.Dispose();
            completionSignal = null;
        }
        SerialPort connection = serial;
        serial = null;
        confirmedMode = null;
        livePlayback = PlaybackKind.Unreported;
        liveClip = 0;
        waitingForBoot = false;
        pendingMode = null;
        previewClip = 0;
        previewStarted = false;
        clipCount = 0;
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

    private void RefreshGamePorts()
    {
        if (gameSerial != null) return;
        string selected = gamePorts.SelectedItem as string;
        string facePort = ports.SelectedItem as string;
        string[] available = SerialPort.GetPortNames();
        Array.Sort(available, StringComparer.OrdinalIgnoreCase);
        gamePorts.Items.Clear();
        foreach (string portName in available)
            if (!StringComparer.OrdinalIgnoreCase.Equals(portName, facePort))
                gamePorts.Items.Add(portName);
        if (selected != null && gamePorts.Items.Contains(selected))
            gamePorts.SelectedItem = selected;
        else if (gamePorts.Items.Count == 1)
            gamePorts.SelectedIndex = 0;
    }

    private void OpenGamePort()
    {
        string selected = gamePorts.SelectedItem as string;
        if (!supportsGamePoses || serial == null || selected == null ||
            StringComparer.OrdinalIgnoreCase.Equals(selected, serial.PortName)) return;

        var connection = new SerialPort(selected, 115200, Parity.None, 8, StopBits.One);
        connection.Encoding = Encoding.ASCII;
        connection.WriteTimeout = 500;
        try { connection.Open(); }
        catch (Exception ex)
        {
            connection.Dispose();
            gameStatus.Text = "게임 포트를 열 수 없음";
            WriteLog(ex.Message);
            return;
        }
        gameSerial = connection;
        requestedGamePose = false;
        gameHandshakeAt = DateTime.UtcNow.AddSeconds(3);
        gameStatus.Text = "게임 보드 응답 대기";
        UpdateButtons();
    }

    private void CloseGamePort(bool resetFace)
    {
        SerialPort connection = gameSerial;
        gameSerial = null;
        bool resetPose = resetFace && lastGamePose > 0;
        lastGamePose = -1;
        discardGameLine = false;
        gameLine.Clear();
        gameStatus.Text = "게임 보드 연결 대기";
        if (connection == null) return;
        try { connection.Dispose(); }
        catch (Exception ex) { WriteLog(ex.Message); }
        if (resetPose) SendGamePose(0);
        UpdateButtons();
    }

    private void SendGamePose(int pose)
    {
        if (pose >= 0 && pose < GamePoseNames.Length)
            TrySendCommand("game " + (char)('0' + pose));
    }

    private void ReadGamePort()
    {
        if (gameSerial == null) return;
        try
        {
            foreach (char character in gameSerial.ReadExisting())
            {
                if (character == '\n')
                {
                    if (!discardGameLine) RelayGamePose(gameLine.ToString().TrimEnd('\r'));
                    gameLine.Clear();
                    discardGameLine = false;
                    if (gameSerial == null) return;
                }
                else if (!discardGameLine)
                {
                    if (gameLine.Length == 8) discardGameLine = true;
                    else gameLine.Append(character);
                }
            }

            if (lastGamePose == -1 && DateTime.UtcNow >= gameHandshakeAt)
            {
                if (requestedGamePose)
                {
                    CloseGamePort(false);
                    gameStatus.Text = "게임 스케치 응답 없음";
                }
                else
                {
                    gameSerial.Write("?");
                    requestedGamePose = true;
                    gameHandshakeAt = DateTime.UtcNow.AddSeconds(2);
                }
            }
        }
        catch (Exception ex)
        {
            CloseGamePort(true);
            gameStatus.Text = "게임 보드 연결 끊김";
            WriteLog(ex.Message);
        }
    }

    private void RelayGamePose(string line)
    {
        if (line.Length != 6 || !line.StartsWith("Game ", StringComparison.Ordinal)) return;
        int pose = line[5] - '0';
        if (pose < 0 || pose >= GamePoseNames.Length || pose == lastGamePose) return;
        lastGamePose = pose;
        gameStatus.Text = gameSerial.PortName + " · " + GamePoseNames[pose];
        WriteLog("GAME RX  " + line);
        SendGamePose(pose);
    }

    private void SendMode(FaceMode requestedMode, string command)
    {
        if (serial == null || waitingForBoot || pendingMode.HasValue) return;

        if (!TrySendCommand(command)) return;

        pendingMode = requestedMode;
        deadline = DateTime.UtcNow.AddSeconds(5);
        SetStatus("보드 응답 대기 중…", AmberColor);
        UpdateButtons();
    }

    private void SelectState(StateDefinition state)
    {
        selectedState = state;
        selectedTransition = null;
        RefreshInspector();
    }

    private void SelectTransition(TransitionDefinition transition)
    {
        selectedState = null;
        selectedTransition = transition;
        RefreshInspector();
        RunSelectedTransition();
    }

    private void RefreshInspector()
    {
        var prior = idleMotions.SelectedItem as IdleChoice;
        idleMotions.Items.Clear();
        if (selectedTransition != null)
        {
            inspectorType.Text = "트랜지션";
            inspectorTitle.Text = selectedTransition.Title;
            inspectorSummary.Text = StateForMode(selectedTransition.From).Title + " → " +
                StateForMode(selectedTransition.To).Title;
        }
        else
        {
            inspectorType.Text = "상태";
            inspectorTitle.Text = selectedState.Title;
            inspectorSummary.Text = "기본 표정 · " + selectedState.Pose;
            if (selectedState.IdleClips.Length != 0)
            {
                idleMotions.Items.Add(new IdleChoice(0, "무작위"));
                int selection = 0;
                foreach (int clip in selectedState.IdleClips)
                {
                    if (prior != null && prior.Clip == clip) selection = idleMotions.Items.Count;
                    idleMotions.Items.Add(new IdleChoice(clip, AnimationName(clip)));
                }
                idleMotions.SelectedIndex = selection;
            }
        }
        UpdateButtons();
    }

    private int SelectedClip()
    {
        if (selectedTransition != null) return selectedTransition.Clip;
        var choice = idleMotions.SelectedItem as IdleChoice;
        return choice == null ? 0 : choice.Clip;
    }

    private void PreviewSelection()
    {
        if (!preview.Enabled) return;
        int clip = SelectedClip();
        if (clip == 0)
        {
            int[] available = Array.FindAll(selectedState.IdleClips, id => id <= clipCount);
            if (available.Length == 0) return;
            clip = available[random.Next(available.Length)];
        }
        StartPreview(clip, "play " + clip);
    }

    private void RunSelectedTransition()
    {
        if (!runTransition.Enabled) return;
        string command = selectedTransition.Command;
        if (command == "login" && supportsLoginResults) command = "login success";
        SendMode(selectedTransition.To, command);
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
        if (response.StartsWith("Playback ", StringComparison.Ordinal))
        {
            AcceptPlayback(response);
            return;
        }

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
            case "GamePoses":
                supportsGamePoses = true;
                UpdateButtons();
                return;
            case "Logout_Idle": confirmedMode = FaceMode.LoggedOut; break;
            case "Logout_Queued":
            case "Logout_Farewell":
                if (response == "Logout_Farewell") confirmedMode = null;
                pendingMode = FaceMode.LoggedOut;
                deadline = DateTime.UtcNow.AddSeconds(15);
                SetStatus(response == "Logout_Queued" ? "로그아웃 대기 중…" : "로그아웃 인사 중…", AmberColor);
                UpdateButtons();
                return;
            default:
                AcceptAnimationResponse(response);
                return;
        }

        if (waitingForBoot || (pendingMode.HasValue && pendingMode != confirmedMode))
        {
            UpdateButtons();
            return;
        }

        pendingMode = null;
        ShowConfirmedState();
    }

    private void AcceptPlayback(string response)
    {
        // Playback B 0, I/T/P with a clip ID, or G with a game pose ID.
        if (response.Length < 12 || response[10] != ' ') return;
        PlaybackKind kind;
        switch (response[9])
        {
            case 'B': kind = PlaybackKind.BasePose; break;
            case 'I': kind = PlaybackKind.Idle; break;
            case 'T': kind = PlaybackKind.Transition; break;
            case 'P': kind = PlaybackKind.Preview; break;
            case 'G': kind = PlaybackKind.Game; break;
            default: return;
        }

        int clip;
        if (!int.TryParse(response.Substring(11), out clip) || clip < 0 || clip > 255 ||
            ((kind == PlaybackKind.BasePose) != (clip == 0)) ||
            (kind == PlaybackKind.Game && clip >= GamePoseNames.Length)) return;

        livePlayback = kind;
        liveClip = clip;
        UpdateLivePlayback();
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
                clipCount = value;
                UpdateButtons();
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

            DialogResult result;
            renamingAnimation = true;
            UpdateButtons();
            try { result = editor.ShowDialog(this); }
            finally
            {
                renamingAnimation = false;
                UpdateButtons();
            }
            if (result != DialogResult.OK) return;
            string updated = name.Text.Replace('\r', ' ').Replace('\n', ' ').Trim();
            if (updated.Length == 0 || updated == current) return;

            var names = new Dictionary<int, string>(animationNames);
            if (updated == DefaultAnimationName(clip)) names.Remove(clip);
            else names[clip] = updated;
            try
            {
                SaveAnimationNames(names);
                animationNames = names;
                RefreshInspector();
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

    private void UpdateLivePlayback()
    {
        string motion;
        if (serial == null)
        {
            motion = "보드 연결 대기";
        }
        else
        {
            switch (livePlayback)
            {
                case PlaybackKind.BasePose:
                    motion = confirmedMode.HasValue
                        ? StateForMode(confirmedMode).Pose + " · 기본 표정"
                        : "기본 표정";
                    break;
                case PlaybackKind.Idle: motion = AnimationName(liveClip) + " · 자동 대기 동작"; break;
                case PlaybackKind.Transition: motion = AnimationName(liveClip) + " · 전환"; break;
                case PlaybackKind.Preview: motion = AnimationName(liveClip) + " · 미리보기"; break;
                case PlaybackKind.Game: motion = GamePoseNames[liveClip] + " · 게임 표정"; break;
                default:
                    motion = clipCount == 0 ? "보드 응답 대기" : "실시간 표시에는 최신 Uno 스케치가 필요합니다";
                    break;
            }
        }
        livePlaybackLabel.Text = "현재 애니메이션  ·  " + motion;
    }

    private void UpdateButtons()
    {
        bool connected = serial != null;
        bool ready = connected && !waitingForBoot && !pendingMode.HasValue;
        bool canPreview = ready && previewClip == 0 && !renamingAnimation;
        ports.Enabled = !connected;
        refresh.Enabled = gameSerial == null;
        connect.Enabled = connected || ports.SelectedIndex >= 0;
        connect.Text = connected ? "연결 끊기" : "연결";
        testAlert.Enabled = canPreview && clipCount >= CompletionClip;
        gamePorts.Enabled = ready && supportsGamePoses && gameSerial == null;
        gameConnect.Enabled = gameSerial != null ||
            (ready && supportsGamePoses && gamePorts.SelectedIndex >= 0);
        gameConnect.Text = gameSerial == null ? "게임 연결" : "게임 끊기";
        gamePoses.Enabled = ready && supportsGamePoses && gameSerial == null;
        gamePreview.Enabled = gamePoses.Enabled;

        int clip = SelectedClip();
        bool editingTransition = selectedTransition != null;
        bool automaticTransition = editingTransition && selectedTransition.Command == null;
        bool hasIdleClips = selectedState != null && selectedState.IdleClips.Length != 0;
        bool hasPreview = clip != 0 || hasIdleClips;
        idleMotions.Visible = hasIdleClips;
        idleMotions.Enabled = hasIdleClips && previewClip == 0;
        runTransition.Visible = editingTransition && !automaticTransition;
        preview.Visible = hasPreview;
        inspectorActions.SetColumnSpan(runTransition, hasPreview ? 1 : 2);
        inspectorActions.SetColumn(preview, editingTransition ? 1 : 0);
        inspectorActions.SetColumnSpan(preview, editingTransition ? 1 : 2);
        rename.Visible = clip != 0;
        rename.Enabled = clip != 0 && previewClip == 0 && !renamingAnimation;
        preview.Enabled = canPreview && (clip == 0
            ? hasIdleClips && selectedState.IdleClips[0] <= clipCount
            : clip <= clipCount);
        preview.Text = previewClip != 0 ? (previewStarted ? "재생 중…" : "대기 중…") : "미리보기";

        StateDefinition currentState = StateForMode(confirmedMode);
        StateDefinition transitionSource = editingTransition ? StateForMode(selectedTransition.From) : null;
        runTransition.Enabled = ready && editingTransition && !automaticTransition && currentState == transitionSource
            && SupportsTransition(selectedTransition);
        if (automaticTransition)
            inspectorMotion.Text = "입력 대기 중 5초 동안 입력이 없으면 잠듭니다. 로그아웃 후에는 인사가 끝날 때부터 셉니다.";
        else if (editingTransition)
            inspectorMotion.Text = clip != 0 ? "전환 동작 · " + AnimationName(clip) : "도착 상태의 기본 표정으로 이동합니다.";
        else
            inspectorMotion.Text = selectedState.IdleRule;

        if (automaticTransition)
            inspectorHint.Text = "보드에서 자동으로 실행됩니다.";
        else if (!connected && (editingTransition || hasPreview))
            inspectorHint.Text = "보드를 연결하면 동작을 시험할 수 있습니다.";
        else if (editingTransition && ready && currentState != transitionSource)
            inspectorHint.Text = transitionSource.Title + " 상태에서 전환을 실행할 수 있습니다.";
        else if (editingTransition && ready && !SupportsTransition(selectedTransition))
            inspectorHint.Text = "이 전환은 최신 Uno 스케치에서 사용할 수 있습니다.";
        else
            inspectorHint.Text = "";

        graph.DisplaySelection(selectedState, selectedTransition, currentState);
        UpdateLivePlayback();
    }

    private bool SupportsTransition(TransitionDefinition transition)
    {
        if (transition.Command == "login fail") return supportsLoginResults;
        if (transition.Command == "typing") return clipCount >= 14;
        return true;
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

    private sealed class AnimatorSurface : Panel
    {
        private const float CanvasWidth = 760F;
        private const float CanvasTop = 92F;
        private const float CanvasHeight = 186F;
        private static readonly Color CanvasColor = Color.FromArgb(20, 24, 29);
        private static readonly Color WireColor = Color.FromArgb(96, 110, 124);
        private static readonly Color DetailColor = Color.FromArgb(181, 190, 201);

        // First-Login-Sleep.png, Login-Idle.png and Amber-Robot-Face.png from the project.
        private static readonly string[] PoseImages =
        {
            "iVBORw0KGgoAAAANSUhEUgAAAUAAAADwCAIAAAD+Tyo8AAAEVUlEQVR4nO3doU5kVwCA4UuDmDrsJhjeAFw7bkl4gbWb1iCp" +
            "rausqy1yTZtaXoAEHFsHb7CGBLuuyIohA6Fly85emP7M96nDneQyObl/zhmGm7s2WR+AqK+W/QaAxQkYwgQMYQKGMAFDmIAh" +
            "TMAQJmAIEzCECRjCBAxhAoYwAUOYgCFMwBAmYAgTMIQJGMIEDGEChjABQ5iAIUzAECZgCBMwhAkYwgQMYQKGMAFDmIAhTMAQ" +
            "JmAIEzCECRjCBAxhAoYwAUOYgCFMwBC2PtaJppuT+fhg53b8hQ7Pr8c6FSzgiS7ms8txLuy1yRgJTzcnY70hWAXTkZKxhYYw" +
            "AUOYgCFMwBAmYAgTMIQJGMIEDGEChjABQ5iAIUzAEDba3UiP8ddv3/7r8a+/fz8f//zN7c0fP/3pBgn4FCswhAkYwp51C313" +
            "q/wQ22Z4PCswhAkYwgQMYQKGMAFDmIAhTMAQJmAIEzCECRjCBAxhAoYwAUOYgCFMwBAmYAgTMIQJGMIEDGEChjABQ5iAIUzA" +
            "ECZgCBMwhAkYwgQMYQKGMAFDmIAhTMAQJmAIEzCECRjCBAxhAoYwAUOYgCFMwBAmYAgTMIQJGMIEDGEChjABQ5iAIUzAELY+" +
            "rJg/ftx58/rVbHx0enXv1XfHH2aDk4uPi51/d3tjNtjf27r30t3f+/aX8+EFMavLsjYZI+Hp5uTs8noIXm2P8c/O7/ncs72w" +
            "emfM6lKSWcWA7y6V+3tbn5XfYo5Or2Zr+8ILe4VZfSQBP9WVN/tx4arny/WKFPtpZvUhAn4+84+1D1nxShez4rM6HWnTunJ/" +
            "xFrAy76SlsWsjsLXSBAmYAgTMIQJGMIEDGEChjABQ5iAIUzAECZgCBMwhAkYwgQMYQKGMAFDmIAhTMAQJmAIEzCECRjCBAxh" +
            "AoYwAUOYgCFMwBAmYAgTMIQJGMIEDGEChjABQ5iAIUzAECZgCBMwhAkYwgQMYQKGMAFDmIAhTMAQJmAIEzCECRjCBAxh68t+" +
            "A4xsd3tjf29rGIY3r1/NDx6dXg3D8O74w8nFRzP+kliBIWxtMsYaPN2cnF1ej3AiWA3TkZKxAkOYgCFMwBAmYAgTMIQJGMIE" +
            "DGEChjABQ5iAIUzAECZgCBMwhAkYwgQMYQKGMAFDmIAhTMAQJmAIEzCECRjCBAxhAoYwAUOYZyPBfzjYnswGhxc3z1L4de/m" +
            "yA/HN0dOvtuYDXZ/f9anT1mBIcyzkWAJPBsJsIWGMp+BIUzAECZgCBMwhAkYwgQMYQKGMAFDmIAhTMAwrPrNDLN/zp6PD3Zu" +
            "x1/o8Pzmdi1YioOnuZjPLq//XwEDz88WGsIEDGEChjABQ5iAIUzAECZgCBMwhAkYwgQMYQKGMAFDmIAhTMAQJmAIEzCECRjC" +
            "BAxhAoYwAUOYgCFMwBAmYAgTMIQJGMIEDGEChjABQ5iAIUzAECZgCBMwhAkYwgQMYQKGMAFDmIAhTMAQJmAYuv4GJCq4w0lp" +
            "w3QAAAAASUVORK5CYII=",
            "iVBORw0KGgoAAAANSUhEUgAAAUAAAADwCAIAAAD+Tyo8AAAGBElEQVR4nO3doW8bZxzH4ctU4DDTSiH9Dxy2mdVSictKq40U" +
            "ZrSkGpxCSldYsik0LCaRHJaNxf9BSaTQMBdO21WpuzWdl1zt9/ve86BrVLk/Xf3JvXeJ73YGDxog1DfbHgC4OwFDMAFDMAFD" +
            "MAFDMAFDMAFDMAFDMAFDMAFDMAFDMAFDMAFDMAFDMAFDMAFDMAFDMAFDMAFDMAFDMAFDMAFDMAFDMAFDMAFDMAFDMAFDMAFD" +
            "MAFDMAFDMAFDMAFDMAFDMAFDMAFDMAFDMAFDMAFDMAFDsAddvdB4b3CzfbD/cfue3ly87+ql4A6+0pv5/LKbN/bOoIuEx3uD" +
            "rgaCPhh3lIwlNAQTMAQTMAQTMAQTMAQTMAQTMAQTMAQTMAQTMAQTMAQTMATr7NNI61j++t1nv777w+832z9/+/HDHz/94QMS" +
            "8CWOwBBMwBBso0vo1aXybSybYX2OwBBMwBBMwBBMwBBMwBBMwBBMwBBMwBBMwBBMwBBMwBBMwBBMwBBMwBBMwBBMwBBMwBBM" +
            "wBBMwBBMwBBMwBBMwBBMwBBMwBBMwBBso09mKMFkNHzx5NHNH589friZf/f47Opm++3pu/niuqmIvbotO4MuEh7vDc4vS3+S" +
            "4NHL/Y3luo7js6vnry+acPbqdpPpxRJ6MhouZ9Oi6m0P/svZdDIaNpns1RLUH/BkNDw5HDelOjkcJzZsrxai/iX0cjZtirc7" +
            "nTVR7NV7soRey9HL/SZBypxZ0x6FzHkfNS+hJ6Nhaee9t3n2+GHKQtpeLUrNAa/+uKh8KdOmzJk47R3UHHDK4Tdr2pQ5E6e9" +
            "g2oDTlmRZs1c/oR1zLy+agOGPqg24MSTn/JnLn/COmZeX7UBJ578lD9z+RPWMfP6qg0Y+qDOgHOvW5Q8ecmz1Tp5TwOGnqgz" +
            "4NzrFiVPXvJstU7e04ChJwQMwQQMwQQMwQQMwQQMwQQMwQQMwQQMwQQMwQQMwQQMweoM+O3puyZTyZOXPFutk/c0YOiJOgPO" +
            "fXhnyZOXPFutk/c0YOiJagNefaB2ivJnLn/COmZeX7UBJ163KH/m8iesY+b1VRsw9EG1ASdetyh/5vInrGPm9VUbcNzJT8q0" +
            "KXMmTnsHNQecdfKTMm3KnInT3kHNAc8X1ynfgI/PrlJWevZqUXYGDzp4lfHe4PzyfVOk5WzaFG93Omui2KuFJFPzEbj19NV5" +
            "U7byJ0yc+WnxE3ai/oDni+uS/y+fvjpPWTyvslcLUX/A7bttdzor7Xz4+OxqdzpLrLdlr5ag/nPgf5iMhqtPytnYw2NXv328" +
            "PX2X2+1n2avbSqZ3AUMJXMQC+nEODLUSMAQTMAQTMAQTMAQTMAQTMAQTMAQTMAQTMAQTMAQTMAQTMAQTMAQTcLDJaFjIi7At" +
            "Ag724smj5Wx65wIno+FyNl29PwlxBBysvWv5yeH4/2bcpntyOO7Drc/r5pY62SajYdth6/js6gs33GrvXLV6G7DQe2JWYOye" +
            "WNyW5WefCfTvv1DfvfV6GHAXt7Rjq+aL6/ni4ujTRL98t83js6vnry82Mh1flyV0/UfjG4665XAE5taj8eTv61Krl5fbK1UW" +
            "zPWxhK5QG+p8YZFcPz9GgmAChmAChmAChmAChmAChmAChmAChmAChmAChmAChmAChmAChmAChmAChmAChmAChmAChmAChmAC" +
            "hmAChmAChmAChmAChmAChmAChmAChmAChmAChmAChmAChmCeDwz/4WA0aDfeLN63G788+fCVH08/fGX+/bDdmPz218OZN8YR" +
            "GILtDLo4Bo/3BueXH74VARtLxhEYggkYggkYggkYggkYggkYggkYggkYggkYggkYggkYggkYmr5/mKH95eyb7YP9j9v39ObC" +
            "ZyTYpoOv82bu6sM/nQUMbJ4lNAQTMAQTMAQTMAQTMAQTMAQTMAQTMAQTMAQTMAQTMAQTMAQTMAQTMAQTMAQTMAQTMAQTMAQT" +
            "MAQTMAQTMAQTMAQTMAQTMAQTMAQTMAQTMAQTMAQTMAQTMAQTMAQTMAQTMAQTMAQTMAQTMAQTMAQTMAQTMDS5/gRqn6YUn0R0" +
            "3AAAAABJRU5ErkJggg==",
            "iVBORw0KGgoAAAANSUhEUgAAAUAAAADwCAIAAAD+Tyo8AAAFe0lEQVR4nO3dIW9VZxzA4cuCuHW1JJh9g9ZtdWsyU9zssplJ" +
            "ZjHL5DKDHRKzBVu3GhLqujn4BhiSWlyREyWlWWC7KZf2/b33edThiss/h/vrec8tJ++t5e0FEPXZTQ8AXJ2AIUzAECZgCBMw" +
            "hAkYwgQMYQKGMAFDmIAhTMAQJmAIEzCECRjCBAxhAoYwAUOYgCFMwBAmYAgTMIQJGMIEDGEChjABQ5iAIUzAECZgCBMwhAkY" +
            "wgQMYQKGMAFDmIAhTMAQJmAIEzCECRjCBAxht9f1Rnt3lxfH93ffHX+kR8/frOut4Ao+0Yf55NV6Pti3lutIeO/ucl0DwSbY" +
            "W1MyltAQJmAIEzCECRjCBAxhAoYwAUOYgCFMwBAmYAgTMIQJGMLW9jTSKs5+//K9r299/9fF8S9fvHv44+e/PSAB/8UVGMIE" +
            "DGHXuoS+vFT+EMtmWJ0rMIQJGMIEDGEChjABQ5iAIUzAECZgCBMwhAkYwgQMYQKGMAFDmIAhTMAQJmAIEzCECRjCBAxhAoYw" +
            "AUOYgCFMwBAmYAgTMIRd684MI9jf2f7h688v/vjNV3eu5+89PD69OH789OWzF68XE3FWb8qt5ToS3ru7PHk1+k6CTx7sXluu" +
            "qzg8Pv324fNFnLN6s8lsxBJ6f2f77OhgqHrPL/5nRwf7O9uLJmd1BPMHvL+z/eeve4tR/fnrXrFhZ3UQ8y+hz44OFsPbOjha" +
            "pDirH8kSeiVPHuwuCipztqZ9EpnzY8y8hN7f2R7tvvdDvvnqTmUh7awOZeaAL/+6aHyVaStzFqe9gpkDrlx+W9NW5ixOewXT" +
            "BlxZkbZmHn/COWZe3bQBwyaYNuDizc/4M48/4Rwzr27agIs3P+PPPP6Ec8y8umkDhk0wZ8Dd7y1Gnnzk2WadfEMDhg0xZ8Dd" +
            "7y1Gnnzk2WadfEMDhg0hYAgTMIQJGMIEDGEChjABQ5iAIUzAECZgCBMwhAkYwuYM+PHTl4umkScfebZZJ9/QgGFDzBlwd/PO" +
            "kScfebZZJ9/QgGFDTBvw5Q21K8afefwJ55h5ddMGXPzeYvyZx59wjplXN23AsAmmDbj4vcX4M48/4Rwzr27agHM3P5VpK3MW" +
            "p72CmQNu3fxUpq3MWZz2CmYO+NmL15UfwIfHp5WVnrM6lFvL22t4l727y5NXbxZDOjs6WAxv6+BokeKsDpLMzFfgc/d+OlmM" +
            "bfwJizPfG37CtZg/4GcvXo/8b3nvp5PK4vkyZ3UQ8wd8/mnbOjga7X748Ph06+CoWO85Z3UE898D/8v+zvblnXKubfPYyz8+" +
            "Hj992e32vZzVm0pm4wKGEfgSC9iMe2CYlYAhTMAQJmAIEzCECRjCBAxhAoYwAUOYgCFMwBAmYAgTMIQJGMIEDGEChjABQ5iA" +
            "IUzAECZgCBMwhAkYwgQMYQKGMAFDmIAhbB07IzGAJw92V9+o7fD49NuHzz/xRFwHV2AIszsh3AC7EwKW0FDmHhjCBAxhAoYw" +
            "AUOYgCFMwBAmYAgTMIQJGMIEDGEChjABQ5iAIUzAECZgCBMwhAkYwgQMYQKGMAFDmIAhTMAQJmAIszcS/I/7O8vzg0cv3pwf" +
            "/Pb121d+fPr2lWffbZ8f7P/xenGNXIEhzN5IcAPsjQRYQkOZe2AIEzCECRjCBAxhAoYwAUOYgCFMwBAmYAgTMCw2/WGG8/+c" +
            "fXF8f/fd8Ud69Pzt41pwI+5/mg/zyas3YwUMXD9LaAgTMIQJGMIEDGEChjABQ5iAIUzAECZgCBMwhAkYwgQMYQKGMAFDmIAh" +
            "TMAQJmAIEzCECRjCBAxhAoYwAUOYgCFMwBAmYAgTMIQJGMIEDGEChjABQ5iAIUzAECZgCBMwhAkYwgQMYQKGMAFDmIBh0fUP" +
            "JclMN4snu6IAAAAASUVORK5CYII="
        };

        private readonly Bitmap[] thumbnails = new Bitmap[PoseImages.Length];
        private readonly StateCard[] cards = new StateCard[States.Length];
        private readonly Button[] labels = new Button[Transitions.Length];
        private readonly ToolTip tips = new ToolTip();
        private StateDefinition selectedState;
        private TransitionDefinition selectedTransition;
        private StateDefinition activeState;
        private float scale = 1F;
        private PointF origin;

        public event Action<StateDefinition> StateSelected;
        public event Action<TransitionDefinition> TransitionSelected;

        public AnimatorSurface()
        {
            BackColor = CanvasColor;
            AccessibleName = "애니메이션 상태 그래프";
            SetStyle(ControlStyles.UserPaint | ControlStyles.AllPaintingInWmPaint |
                ControlStyles.OptimizedDoubleBuffer | ControlStyles.ResizeRedraw, true);
            for (int i = 0; i < thumbnails.Length; i++)
            {
                using (var stream = new MemoryStream(Convert.FromBase64String(PoseImages[i])))
                using (var image = Image.FromStream(stream))
                    thumbnails[i] = new Bitmap(image);
            }

            foreach (StateDefinition state in States)
            {
                var card = new StateCard(state, thumbnails[(int)state.Art]);
                card.Click += delegate
                {
                    var select = StateSelected;
                    if (select != null) select(state);
                };
                cards[(int)state.Mode] = card;
                Controls.Add(card);
                tips.SetToolTip(card, state.Title + " · " + state.Pose);
            }

            for (int i = 0; i < Transitions.Length; i++)
            {
                TransitionDefinition edge = Transitions[i];
                var tag = MakeButton(edge.Title);
                tag.Dock = DockStyle.None;
                tag.Margin = Padding.Empty;
                tag.Font = new Font("Malgun Gothic", 8.5F, FontStyle.Bold);
                StateDefinition from = StateForMode(edge.From);
                StateDefinition to = StateForMode(edge.To);
                tag.AccessibleDescription = from == to
                    ? from.Title + "에서 재생 후 같은 상태로 복귀"
                    : from.Title + "에서 " + to.Title + "로 전환";
                tag.Cursor = Cursors.Hand;
                tag.Click += delegate { ChooseTransition(edge); };
                labels[i] = tag;
                Controls.Add(tag);
                tips.SetToolTip(tag, edge.Command == null ? tag.Text + " · 자동 전환" : tag.AccessibleDescription);
            }
            Arrange();
        }

        public void DisplaySelection(StateDefinition state, TransitionDefinition transition, StateDefinition active)
        {
            if (selectedState == state && selectedTransition == transition && activeState == active) return;
            selectedState = state;
            selectedTransition = transition;
            activeState = active;
            foreach (StateDefinition node in States)
                cards[(int)node.Mode].Highlight(node == selectedState, node == activeState);
            for (int i = 0; i < labels.Length; i++)
            {
                bool selected = Transitions[i] == selectedTransition;
                labels[i].BackColor = selected ? SelectionFillColor : PanelColor;
                labels[i].FlatAppearance.BorderColor = selected ? SelectionBorderColor : WireColor;
            }
            Invalidate();
        }

        protected override void OnSizeChanged(EventArgs args)
        {
            base.OnSizeChanged(args);
            if (cards != null && labels != null && cards[cards.Length - 1] != null
                && labels[labels.Length - 1] != null) Arrange();
        }

        private void Arrange()
        {
            scale = Math.Max(0.1F, Math.Min((ClientSize.Width - 8F) / CanvasWidth,
                (ClientSize.Height - 8F) / CanvasHeight));
            origin = new PointF((ClientSize.Width - CanvasWidth * scale) / 2F,
                (ClientSize.Height - CanvasHeight * scale) / 2F - CanvasTop * scale);
            foreach (StateDefinition state in States)
                cards[(int)state.Mode].Bounds = ScaleRect(state.Bounds);
            for (int i = 0; i < labels.Length; i++)
                labels[i].Bounds = ScaleRect(Transitions[i].LabelBounds);
            Invalidate();
        }

        private Rectangle ScaleRect(Rectangle bounds)
        {
            return new Rectangle(
                (int)Math.Round(origin.X + bounds.X * scale),
                (int)Math.Round(origin.Y + bounds.Y * scale),
                (int)Math.Round(bounds.Width * scale),
                (int)Math.Round(bounds.Height * scale));
        }

        private PointF ScalePoint(Point point)
        {
            return new PointF(origin.X + point.X * scale, origin.Y + point.Y * scale);
        }

        protected override void OnPaint(PaintEventArgs args)
        {
            base.OnPaint(args);
            Graphics g = args.Graphics;
            using (var dot = new SolidBrush(Color.FromArgb(39, 46, 55)))
            {
                for (int y = 14; y < ClientSize.Height; y += 18)
                    for (int x = 14; x < ClientSize.Width; x += 18)
                        g.FillRectangle(dot, x, y, 1, 1);
            }

            g.SmoothingMode = SmoothingMode.AntiAlias;
            foreach (TransitionDefinition edge in Transitions)
            {
                if (edge != selectedTransition) DrawEdge(g, edge, WireColor, 1.6F);
            }
            if (selectedTransition != null) DrawEdge(g, selectedTransition, SelectionBorderColor, 2.6F);
        }

        private void DrawEdge(Graphics g, TransitionDefinition edge, Color color, float width)
        {
            PointF[] points = Array.ConvertAll(edge.Route, ScalePoint);
            PointF end = points[points.Length - 1];
            PointF previous = points[points.Length - 2];
            float dx = end.X - previous.X, dy = end.Y - previous.Y;
            float length = (float)Math.Sqrt(dx * dx + dy * dy);
            dx /= length;
            dy /= length;
            float arrow = Math.Min(length, Math.Max(7F, 10F * scale));
            PointF tail = new PointF(end.X - dx * arrow, end.Y - dy * arrow);
            points[points.Length - 1] = tail;

            using (var pen = new Pen(color, width))
            using (var brush = new SolidBrush(color))
            {
                pen.LineJoin = LineJoin.Round;
                g.DrawLines(pen, points);
                g.FillPolygon(brush, new[]
                {
                    end,
                    new PointF(tail.X - dy * arrow * 0.48F, tail.Y + dx * arrow * 0.48F),
                    new PointF(tail.X + dy * arrow * 0.48F, tail.Y - dx * arrow * 0.48F)
                });
            }
        }

        protected override void OnMouseClick(MouseEventArgs args)
        {
            base.OnMouseClick(args);
            if (args.Button != MouseButtons.Left) return;
            TransitionDefinition nearest = null;
            float distance = 64F;
            foreach (TransitionDefinition edge in Transitions)
            {
                for (int i = 1; i < edge.Route.Length; i++)
                {
                    float candidate = DistanceSquared(args.Location, ScalePoint(edge.Route[i - 1]),
                        ScalePoint(edge.Route[i]));
                    if (candidate < distance)
                    {
                        nearest = edge;
                        distance = candidate;
                    }
                }
            }
            if (nearest != null) ChooseTransition(nearest);
        }

        private static float DistanceSquared(Point point, PointF start, PointF end)
        {
            float dx = end.X - start.X, dy = end.Y - start.Y;
            float fraction = ((point.X - start.X) * dx + (point.Y - start.Y) * dy) / (dx * dx + dy * dy);
            fraction = Math.Max(0F, Math.Min(1F, fraction));
            float x = point.X - (start.X + fraction * dx);
            float y = point.Y - (start.Y + fraction * dy);
            return x * x + y * y;
        }

        private void ChooseTransition(TransitionDefinition edge)
        {
            var select = TransitionSelected;
            if (select != null) select(edge);
        }

        protected override void Dispose(bool disposing)
        {
            if (disposing)
            {
                tips.Dispose();
                foreach (Bitmap thumbnail in thumbnails)
                    if (thumbnail != null) thumbnail.Dispose();
            }
            base.Dispose(disposing);
        }

        private sealed class StateCard : Button
        {
            private readonly StateDefinition definition;
            private readonly Bitmap art;
            private readonly Font titleFont = new Font("Malgun Gothic", 9.5F, FontStyle.Bold);
            private readonly Font poseFont = new Font("Malgun Gothic", 8.25F);
            private bool selected;
            private bool active;

            public StateCard(StateDefinition definition, Bitmap art)
            {
                this.definition = definition;
                this.art = art;
                Text = definition.Title;
                AccessibleDescription = "기본 표정 · " + definition.Pose;
                FlatStyle = FlatStyle.Flat;
                Margin = Padding.Empty;
                Cursor = Cursors.Hand;
                SetStyle(ControlStyles.UserPaint | ControlStyles.OptimizedDoubleBuffer, true);
            }

            public void Highlight(bool selection, bool current)
            {
                selected = selection;
                active = current;
                Invalidate();
            }

            protected override void OnPaint(PaintEventArgs args)
            {
                var g = args.Graphics;
                g.Clear(active ? Color.FromArgb(47, 43, 34) : selected ? SelectionFillColor : PanelColor);
                Color borderColor = active ? AmberColor : selected ? SelectionBorderColor : WireColor;
                using (var border = new Pen(borderColor, selected || active ? 2F : 1F))
                    g.DrawRectangle(border, 0, 0, Width - 1, Height - 1);
                if (active)
                {
                    using (var accent = new SolidBrush(AmberColor))
                        g.FillRectangle(accent, 1, 1, 3, Height - 2);
                }

                int thumbWidth = Math.Min(41, Math.Max(22, Width - 111));
                int thumbHeight = Math.Max(1, Math.Min(30, Height - 12));
                var bounds = new Rectangle(8, (Height - thumbHeight) / 2, thumbWidth, thumbHeight);
                g.InterpolationMode = InterpolationMode.NearestNeighbor;
                g.PixelOffsetMode = PixelOffsetMode.Half;
                g.DrawImage(art, bounds, new Rectangle(art.Width / 7, art.Height / 5,
                    art.Width * 5 / 7, art.Height * 3 / 5), GraphicsUnit.Pixel);

                int x = bounds.Right + 7;
                var flags = TextFormatFlags.EndEllipsis | TextFormatFlags.SingleLine |
                    TextFormatFlags.VerticalCenter | TextFormatFlags.NoPadding;
                TextRenderer.DrawText(g, definition.Title, titleFont, new Rectangle(x, Height / 2 - 17,
                    Math.Max(1, Width - x - 4), 20), TextColor, flags);
                TextRenderer.DrawText(g, definition.Pose, poseFont, new Rectangle(x, Height / 2 + 3,
                    Math.Max(1, Width - x - 4), 19), DetailColor, flags);
                if (Focused && ShowFocusCues)
                    ControlPaint.DrawFocusRectangle(g, new Rectangle(3, 3, Width - 6, Height - 6));
            }

            protected override void Dispose(bool disposing)
            {
                if (disposing)
                {
                    titleFont.Dispose();
                    poseFont.Dispose();
                }
                base.Dispose(disposing);
            }
        }
    }

}
