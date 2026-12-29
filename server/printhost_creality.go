package main

import (
	"bufio"
	"bytes"
	"context"
	"crypto/rand"
	"crypto/sha1"
	"encoding/base64"
	"encoding/binary"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"maps"
	"math"
	"net"
	"net/http"
	"net/url"
	"path"
	"strconv"
	"strings"
	"time"
)

type crealityDriver struct{ baseDriver }

func (crealityDriver) capabilities() printerCapabilities {
	return printerCapabilities{label: "Creality (LAN)", hostType: "crealityprint", output: "gcode", cfs: true}
}

func (crealityDriver) importProfile(edit *connectionEdit, _ map[string]string) { importHost(edit) }

func (crealityDriver) address(edit *connectionEdit, sp *storedPrinter) (*url.URL, error) {
	sp.Host = edit.Host
	return hostAddress(edit.Host, "9999"), nil
}

func (crealityDriver) validate(p *PrinterConfig, _, _ string) error {
	if err := validateHost(p); err != nil {
		return err
	}
	if p.URL != "" || p.TLS != "" || p.Serial != "" {
		return errors.New("Creality LAN printers want the Host IP field instead of a URL.")
	}
	return nil
}

func crealityTarget(ctx context.Context, p *PrinterConfig, port string) (string, error) {
	target, err := p.hosts.resolve(ctx, &url.URL{Scheme: "tcp", Host: net.JoinHostPort(p.Host, port)})
	if err != nil {
		var refused *hostRefusal
		if errors.As(err, &refused) {
			audit(map[string]any{"event": "printer_host_refused", "printer": p.Printer, "reason": refused.reason})
		}
		return "", err
	}
	return target.String(), nil
}

func crealityHTTPClient(ctx context.Context, p *PrinterConfig) (*http.Client, string, error) {
	target, err := crealityTarget(ctx, p, "80")
	if err != nil {
		return nil, "", err
	}
	dial := func(ctx context.Context, network, _ string) (net.Conn, error) {
		conn, err := printerDialer().DialContext(ctx, "tcp", target)
		if err == nil {
			limitSendBuffer(conn)
		}
		return conn, err
	}
	client := &http.Client{
		Transport:     &http.Transport{Proxy: nil, DialContext: dial, ResponseHeaderTimeout: 2 * time.Minute, DisableKeepAlives: true},
		CheckRedirect: func(*http.Request, []*http.Request) error { return http.ErrUseLastResponse },
	}
	return client, "http://" + p.Host, nil
}

func crealityInfo(ctx context.Context, p *PrinterConfig) string {
	rctx, cancel := context.WithTimeout(ctx, 5*time.Second)
	defer cancel()
	client, base, err := crealityHTTPClient(rctx, p)
	if err != nil {
		return ""
	}
	req, err := http.NewRequestWithContext(rctx, "GET", base+"/info", nil)
	if err != nil {
		return ""
	}
	resp, err := client.Do(req)
	if err != nil {
		return ""
	}
	defer resp.Body.Close()
	if resp.StatusCode < 200 || resp.StatusCode > 299 {
		return ""
	}
	var info struct {
		Model string `json:"model"`
	}
	raw, _ := io.ReadAll(io.LimitReader(resp.Body, 64<<10))
	if decodeLoose(raw, &info) != nil {
		return ""
	}
	return strings.TrimSpace(info.Model)
}

func crealityDisplayModel(model string) string {
	if name, ok := map[string]string{
		"F008": "K2 Plus",
		"F012": "K2 Pro",
		"F021": "K2",
		"F022": "SPARKX i7",
	}[model]; ok {
		return name
	}
	return model
}

func crealityK1Family(model string) bool {
	switch model {
	case "K1", "K1 SE", "K1C", "K1 Max", "K1_CFS-C", "CR-K1", "CR-K1 Max":
		return true
	}
	return false
}

func crealityGcodePath(model, name string) string {
	if crealityK1Family(model) {
		return "/usr/data/printer_data/gcodes/" + name
	}
	return "/mnt/UDISK/printer_data/gcodes/" + name
}

func crealitySafeFilename(name string) string {
	name = strings.ReplaceAll(name, " ", "_")
	if name == "" {
		return "print.gcode"
	}
	return name
}

type crealityWS struct {
	conn net.Conn
	br   *bufio.Reader
	stop func() bool
}

func dialCrealityWS(ctx context.Context, p *PrinterConfig) (*crealityWS, error) {
	target, err := crealityTarget(ctx, p, "9999")
	if err != nil {
		return nil, err
	}
	conn, err := printerDialer().DialContext(ctx, "tcp", target)
	if err != nil {
		return nil, netError(err, "the printer")
	}
	conn.SetDeadline(time.Now().Add(10 * time.Second))
	c := &crealityWS{conn: conn, br: bufio.NewReader(conn), stop: context.AfterFunc(ctx, func() { conn.Close() })}
	var nonce [16]byte
	rand.Read(nonce[:])
	key := base64.StdEncoding.EncodeToString(nonce[:])
	host := net.JoinHostPort(p.Host, "9999")
	fmt.Fprintf(conn, "GET / HTTP/1.1\r\nHost: %s\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n\r\n", host, key)
	resp, err := http.ReadResponse(c.br, nil)
	if err != nil {
		c.stop()
		conn.Close()
		return nil, netError(err, "the printer")
	}
	resp.Body.Close()
	accept := sha1.Sum([]byte(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11"))
	if resp.StatusCode != http.StatusSwitchingProtocols || resp.Header.Get("Sec-WebSocket-Accept") != base64.StdEncoding.EncodeToString(accept[:]) {
		c.stop()
		conn.Close()
		return nil, errors.New("The printer refused the WebSocket connection on port 9999.")
	}
	conn.SetDeadline(time.Time{})
	return c, nil
}

func (c *crealityWS) close() {
	c.conn.SetWriteDeadline(time.Now().Add(time.Second))
	c.writeFrame(0x8, nil)
	c.stop()
	c.conn.Close()
}

func (c *crealityWS) writeFrame(opcode byte, payload []byte) error {
	frame := []byte{0x80 | opcode}
	switch n := len(payload); {
	case n < 126:
		frame = append(frame, 0x80|byte(n))
	case n <= 0xffff:
		frame = append(frame, 0x80|126, byte(n>>8), byte(n))
	default:
		frame = binary.BigEndian.AppendUint64(append(frame, 0x80|127), uint64(n))
	}
	var mask [4]byte
	rand.Read(mask[:])
	frame = append(frame, mask[:]...)
	for i, b := range payload {
		frame = append(frame, b^mask[i%4])
	}
	_, err := c.conn.Write(frame)
	return err
}

func (c *crealityWS) sendJSON(v any) error {
	b, err := json.Marshal(v)
	if err != nil {
		return err
	}
	c.conn.SetWriteDeadline(time.Now().Add(10 * time.Second))
	return c.writeFrame(0x1, b)
}

func (c *crealityWS) readMessage() ([]byte, error) {
	var msg []byte
	for {
		var hdr [2]byte
		if _, err := io.ReadFull(c.br, hdr[:]); err != nil {
			return nil, err
		}
		length := uint64(hdr[1] & 0x7f)
		switch length {
		case 126:
			var ext [2]byte
			if _, err := io.ReadFull(c.br, ext[:]); err != nil {
				return nil, err
			}
			length = uint64(binary.BigEndian.Uint16(ext[:]))
		case 127:
			var ext [8]byte
			if _, err := io.ReadFull(c.br, ext[:]); err != nil {
				return nil, err
			}
			length = binary.BigEndian.Uint64(ext[:])
		}
		if length > 2<<20 || uint64(len(msg))+length > 2<<20 {
			return nil, errors.New("The printer sent an oversized WebSocket message.")
		}
		var mask [4]byte
		if hdr[1]&0x80 != 0 {
			if _, err := io.ReadFull(c.br, mask[:]); err != nil {
				return nil, err
			}
		}
		payload := make([]byte, length)
		if _, err := io.ReadFull(c.br, payload); err != nil {
			return nil, err
		}
		for i := range payload {
			payload[i] ^= mask[i%4]
		}
		switch hdr[0] & 0x0f {
		case 0x8:
			return nil, io.EOF
		case 0x9:
			c.conn.SetWriteDeadline(time.Now().Add(10 * time.Second))
			if err := c.writeFrame(0xA, payload); err != nil {
				return nil, err
			}
		case 0x0, 0x1, 0x2:
			if msg = append(msg, payload...); hdr[0]&0x80 != 0 {
				if bytes.Contains(msg, []byte("heart_beat")) {
					c.conn.SetWriteDeadline(time.Now().Add(5 * time.Second))
					c.writeFrame(0x1, []byte("ok"))
					msg = msg[:0]
					continue
				}
				return msg, nil
			}
		}
	}
}

type crealityPacket struct {
	State            *int         `json:"state"`
	NozzleTemp       *float64     `json:"nozzleTemp"`
	TargetNozzleTemp *float64     `json:"targetNozzleTemp"`
	BedTemp0         *float64     `json:"bedTemp0"`
	TargetBedTemp0   *float64     `json:"targetBedTemp0"`
	BoxTemp          *float64     `json:"boxTemp"`
	TargetBoxTemp    *float64     `json:"targetBoxTemp"`
	PrintProgress    *float64     `json:"printProgress"`
	PrintJobTime     *int         `json:"printJobTime"`
	PrintLeftTime    *int         `json:"printLeftTime"`
	Layer            *int         `json:"layer"`
	TotalLayer       *int         `json:"TotalLayer"`
	PrintFileName    *string      `json:"printFileName"`
	LightSw          *int         `json:"lightSw"`
	Feedrate         *float64     `json:"curFeedratePct"`
	Flowrate         *float64     `json:"curFlowratePct"`
	PartFan          *float64     `json:"modelFanPct"`
	CaseFan          *float64     `json:"caseFanPct"`
	AuxFan           *float64     `json:"auxiliaryFanPct"`
	Model            *string      `json:"model"`
	CFSConnect       *int         `json:"cfsConnect"`
	CFS              *crealityCFS `json:"boxsInfo"`
	Err              *struct {
		ErrCode replyCode `json:"errcode"`
	} `json:"err"`
}

type crealityState struct {
	state        int
	hasNozzle    bool
	nozzle       float64
	targetNozzle float64
	hasBed       bool
	bed          float64
	targetBed    float64
	hasBox       bool
	box          float64
	targetBox    float64
	hasProgress  bool
	progress     float64
	jobTime      int
	leftTime     int
	layer        int
	totalLayer   int
	fileName     string
	hasLight     bool
	light        bool
	model        string
	errCode      int
	cfsSlots     int
	feedrate     *int
	flowrate     *int
	fans         map[string]float64
}

func (s *crealityState) apply(p crealityPacket) bool {
	changed := false
	slots := s.cfsSlots
	if p.CFS != nil && p.CFS.Boxes != nil {
		slots = p.CFS.slotCapacity()
	}
	if p.CFSConnect != nil {
		switch *p.CFSConnect {
		case 0:
			slots = 0
		case 1:
			slots = max(slots, crealitySlotsPerBox)
		}
	}
	if slots != s.cfsSlots {
		s.cfsSlots = slots
		changed = true
	}
	if p.State != nil {
		s.state = *p.State
		changed = true
	}
	if p.NozzleTemp != nil {
		s.nozzle = *p.NozzleTemp
		s.hasNozzle = true
		changed = true
	}
	if p.TargetNozzleTemp != nil {
		s.targetNozzle = *p.TargetNozzleTemp
		s.hasNozzle = true
		changed = true
	}
	if p.BedTemp0 != nil {
		s.bed = *p.BedTemp0
		s.hasBed = true
		changed = true
	}
	if p.TargetBedTemp0 != nil {
		s.targetBed = *p.TargetBedTemp0
		s.hasBed = true
		changed = true
	}
	if p.BoxTemp != nil {
		s.box = *p.BoxTemp
		s.hasBox = true
		changed = true
	}
	if p.TargetBoxTemp != nil {
		s.targetBox = *p.TargetBoxTemp
		changed = true
	}
	if p.PrintProgress != nil {
		s.progress = *p.PrintProgress
		s.hasProgress = true
		changed = true
	}
	if p.PrintJobTime != nil {
		s.jobTime = *p.PrintJobTime
		changed = true
	}
	if p.PrintLeftTime != nil {
		s.leftTime = *p.PrintLeftTime
		changed = true
	}
	if p.Layer != nil {
		s.layer = *p.Layer
		changed = true
	}
	if p.TotalLayer != nil {
		s.totalLayer = *p.TotalLayer
		changed = true
	}
	if p.PrintFileName != nil {
		s.fileName = *p.PrintFileName
		changed = true
	}
	if p.LightSw != nil {
		s.light = *p.LightSw != 0
		s.hasLight = true
		changed = true
	}
	for into, value := range map[**int]*float64{&s.feedrate: p.Feedrate, &s.flowrate: p.Flowrate} {
		if value != nil && *value > 0 {
			*into = ptr(int(math.Round(*value)))
			changed = true
		}
	}
	for name, value := range map[string]*float64{"part": p.PartFan, "chamber": p.CaseFan, "auxiliary": p.AuxFan} {
		if value != nil {
			fans := maps.Clone(s.fans)
			if fans == nil {
				fans = map[string]float64{}
			}
			fans[name] = math.Round(min(100, max(0, *value)))
			s.fans, changed = fans, true
		}
	}
	if p.Model != nil && *p.Model != "" {
		s.model = strings.TrimSpace(*p.Model)
		changed = true
	}
	if p.Err != nil {
		s.errCode = int(p.Err.ErrCode)
		changed = true
	}
	return changed
}

func (s *crealityState) status() PrinterStatus {
	round := func(v float64) float64 { return math.Round(v*10) / 10 }
	st := PrinterStatus{Online: true, State: "idle", CFSSlots: s.cfsSlots}
	switch s.state {
	case 0, 4:
		st.State = "idle"
	case 1:
		st.State = "printing"
	case 2:
		st.State = "finished"
	case 3:
		st.State = "failed"
	case 5:
		st.State = "paused"
	case 6:
		st.State = "busy"
	}
	if s.hasNozzle {
		st.Nozzle = &Temp{Actual: round(s.nozzle), Target: round(s.targetNozzle)}
	}
	if s.hasBed {
		st.Bed = &Temp{Actual: round(s.bed), Target: round(s.targetBed)}
	}
	if s.hasBox && s.box != 0 {
		st.Chamber = &Temp{Actual: round(s.box), Target: round(s.targetBox)}
	}
	if s.hasLight {
		st.Light = ptr(s.light)
	}
	if st.State == "printing" || st.State == "paused" {
		if s.fileName != "" {
			st.File = path.Base(s.fileName)
		}
		if s.hasProgress {
			st.Progress = ptr(min(1, max(0, s.progress/100)))
		}
		if s.jobTime > 0 {
			st.Elapsed = ptr(s.jobTime)
		}
		if s.leftTime > 0 {
			st.Remaining = ptr(s.leftTime)
		}
		if s.totalLayer > 0 {
			st.Layer, st.Layers = ptr(s.layer), ptr(s.totalLayer)
		}
	}
	controls := &BambuControls{Fans: map[string]BambuControl{}}
	for name := range s.fans {
		controls.Fans[name] = BambuControl{Index: crealityFans[name], Max: 100, Modern: true}
	}
	if st.SpeedPercent = s.feedrate; s.feedrate != nil {
		controls.Speed = &BambuControl{Min: 10, Max: 200}
	}
	if st.FlowPercent = s.flowrate; s.flowrate != nil {
		controls.Flow = &BambuControl{Min: 50, Max: 150}
	}
	if st.Fans = s.fans; len(s.fans) > 0 || controls.Speed != nil || controls.Flow != nil {
		st.Controls = controls
	}
	if s.errCode > 0 {
		st.Messages = []PrinterMessage{{Code: strconv.Itoa(s.errCode)}}
	}
	return st
}

func (crealityDriver) send(ctx context.Context, u *upload) (string, error) {
	safeName := crealitySafeFilename(u.filename)
	model := crealityInfo(ctx, u.printer)
	client, base, err := crealityHTTPClient(ctx, u.printer)
	if err != nil {
		return "", err
	}
	target := base + "/upload/" + url.PathEscape(safeName)
	req, err := multipartUpload(ctx, target, "file", safeName, u.size, progressReader{io.LimitReader(u.file, u.size), u.progress}, nil)
	if err != nil {
		return "", err
	}
	resp, err := client.Do(req)
	if err != nil {
		return "", netError(err, "the printer")
	}
	defer resp.Body.Close()
	if resp.StatusCode < 200 || resp.StatusCode > 299 {
		return "", fmt.Errorf("The printer returned HTTP %d%s", resp.StatusCode, printerMessage(resp))
	}
	if !u.start {
		return "Uploaded " + safeName + " to " + u.printer.Name + ".", nil
	}
	u.starting()
	ws, err := dialCrealityWS(ctx, u.printer)
	if err != nil {
		return "", err
	}
	defer ws.close()
	var before crealityState
	ws.conn.SetReadDeadline(time.Now().Add(2 * time.Second))
	if raw, err := ws.readMessage(); err == nil {
		var pkt crealityPacket
		if decodeLoose(raw, &pkt) == nil {
			before.apply(pkt)
		}
	}
	ws.conn.SetReadDeadline(time.Time{})
	model = cmpOr(model, before.model)
	cmd := map[string]any{
		"method": "set",
		"params": map[string]any{
			"opGcodeFile": "printprt:" + crealityGcodePath(model, safeName),
		},
	}
	if err := ws.sendJSON(cmd); err != nil {
		return "", netError(err, "the printer")
	}
	if started, err := ws.awaitStart(before.errCode); err != nil {
		return "", err
	} else if !started {
		return u.unconfirmed(), nil
	}
	return "Uploaded " + safeName + " to " + u.printer.Name + " and started printing.", nil
}

func (c *crealityWS) awaitStart(oldCode int) (bool, error) {
	c.conn.SetReadDeadline(time.Now().Add(3 * time.Second))
	repeated := false
	for {
		raw, err := c.readMessage()
		if err != nil {
			if repeated {
				return false, crealityStartRefused(oldCode)
			}
			return false, nil
		}
		var pkt crealityPacket
		if decodeLoose(raw, &pkt) != nil || pkt.State == nil {
			continue
		}
		if *pkt.State == 1 {
			return true, nil
		}
		if *pkt.State == 0 && pkt.Err != nil && pkt.Err.ErrCode != 0 {
			if code := int(pkt.Err.ErrCode); code != oldCode {
				return false, crealityStartRefused(code)
			}
			repeated = true
		}
	}
}

func crealityStartRefused(code int) error {
	return &connError{"refused", fmt.Sprintf("The printer refused to start (code %d).", code)}
}

func (crealityDriver) status(ctx context.Context, mon *monitor, _ string) error {
	var state crealityState
	for {
		refused, err := watchCreality(ctx, mon, &state, !mon.noCFS)
		if !refused || ctx.Err() != nil {
			return err
		}
		mon.noCFS = true
	}
}

func watchCreality(ctx context.Context, mon *monitor, state *crealityState, probe bool) (bool, error) {
	ws, err := dialCrealityWS(ctx, mon.cfg)
	if err != nil {
		return false, err
	}
	defer ws.close()
	var asked time.Time
	first, known := true, false
	for {
		select {
		case <-mon.poke:
		default:
		}
		ws.conn.SetReadDeadline(time.Now().Add(30 * time.Second))
		raw, err := ws.readMessage()
		if err != nil {
			if ctx.Err() != nil {
				return false, ctx.Err()
			}
			return !asked.IsZero() && time.Since(asked) < 10*time.Second, netError(err, "the printer")
		}
		var pkt crealityPacket
		if decodeLoose(raw, &pkt) != nil {
			continue
		}
		if state.apply(pkt) {
			mon.publish(state.status())
		}
		if pkt.CFS != nil {
			asked = time.Time{}
			known = true
		}
		attached := pkt.CFSConnect != nil && *pkt.CFSConnect == 1
		if pkt.CFSConnect != nil && *pkt.CFSConnect == 0 {
			known = false
		}
		if probe && !known && (attached || first && pkt.CFSConnect == nil && state.model != "F005") {
			asked = time.Now()
			known = true
			ws.requestCFS()
		}
		first = false
	}
}

func (crealityDriver) test(ctx context.Context, p *PrinterConfig, _ string) PrinterTest {
	model := crealityInfo(ctx, p)
	ws, err := dialCrealityWS(ctx, p)
	if err != nil {
		return hostFailure(err)
	}
	defer ws.close()
	ws.conn.SetReadDeadline(time.Now().Add(5 * time.Second))
	for i := 0; i < 5; i++ {
		raw, err := ws.readMessage()
		if err != nil {
			if model != "" {
				break
			}
			return hostFailure(netError(err, "the printer"))
		}
		var pkt crealityPacket
		if decodeLoose(raw, &pkt) == nil {
			if model == "" && pkt.Model != nil && *pkt.Model != "" {
				model = strings.TrimSpace(*pkt.Model)
			}
			break
		}
	}
	display := crealityDisplayModel(model)
	return PrinterTest{OK: true, Stage: "ok", Message: "Connected to " + cmpOr(display, "the Creality printer"), Model: display}
}

var crealityFans = map[string]int{"part": 0, "chamber": 1, "auxiliary": 2}

func crealitySet(ctx context.Context, p *PrinterConfig, params map[string]any) error {
	ws, err := dialCrealityWS(ctx, p)
	if err != nil {
		return err
	}
	defer ws.close()
	if err := ws.sendJSON(map[string]any{"method": "set", "params": params}); err != nil {
		return netError(err, "the printer")
	}
	ws.conn.SetReadDeadline(time.Now().Add(500 * time.Millisecond))
	ws.readMessage()
	return nil
}

func (crealityDriver) control(ctx context.Context, _ *Server, p *PrinterConfig, _, action string) (*commandResult, error) {
	switch action {
	case "pause":
		return nil, crealitySet(ctx, p, map[string]any{"pause": 1})
	case "resume":
		return nil, crealitySet(ctx, p, map[string]any{"pause": 0})
	case "stop":
		return nil, crealitySet(ctx, p, map[string]any{"stop": 1})
	default:
		return nil, errors.New("This connection only speaks pause, resume, and stop.")
	}
}

func (crealityDriver) controlDevice(ctx context.Context, _ *Server, p *PrinterConfig, _ string, in bambuControlRequest, st PrinterStatus) (*commandResult, error) {
	if in.Value == nil {
		return nil, errors.New("Pick a real printer control and a whole-number value!")
	}
	v := *in.Value
	if in.tuning() {
		if _, err := st.tune(in); err != nil {
			return nil, err
		}
		return nil, crealitySet(ctx, p, map[string]any{map[string]string{"speed_percent": "setFeedratePct", "flow_percent": "setFlowratePct"}[in.Control]: v})
	}
	if in.Control == "fan" {
		channel, ok := crealityFans[in.Fan]
		if _, reported := st.Fans[in.Fan]; !ok || !reported || v < 0 || v > 100 {
			return nil, fmt.Errorf("No controllable fan named %q.", in.Fan)
		}
		return nil, crealitySet(ctx, p, map[string]any{"gcodeCmd": fmt.Sprintf("M106 P%d S%d", channel, int(math.Round(float64(v)*255/100)))})
	}
	switch {
	case in.Control == "nozzle" && v >= 0 && v <= 320:
		return nil, crealitySet(ctx, p, map[string]any{"nozzleTempControl": v})
	case in.Control == "bed" && v >= 0 && v <= 120:
		return nil, crealitySet(ctx, p, map[string]any{"bedTempControl": map[string]any{"num": 0, "val": v}})
	case in.Control == "light" && (v == 0 || v == 1):
		return nil, crealitySet(ctx, p, map[string]any{"lightSw": v})
	case in.Control == "nozzle" || in.Control == "bed":
		return nil, errors.New("Whoa, that target temp is outside what this printer supports.")
	}
	return nil, errors.New("This connection only lets you adjust temperatures, fans, speed, flow, and the light.")
}
