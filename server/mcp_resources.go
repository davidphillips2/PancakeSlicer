package main

import (
	"bytes"
	"cmp"
	"encoding/json"
	"fmt"
	"net/url"
	"slices"
	"strings"
)

type mcpResource struct {
	URI      string `json:"uri,omitempty"`
	Template string `json:"uriTemplate,omitempty"`
	Name     string `json:"name"`
	Text     string `json:"description,omitempty"`
	Mime     string `json:"mimeType"`
}

var mcpFixedResources = []mcpResource{
	{URI: "pancake://fleet", Name: "Fleet", Text: "Live state of every printer", Mime: "application/json"},
	{URI: "pancake://workspace", Name: "Open plate", Text: "The plate open in the app", Mime: "application/json"},
	{URI: "pancake://settings", Name: "Server settings", Mime: "application/json"},
	{URI: "pancake://llms", Name: "API guide", Text: "Short guide to the HTTP API and CLI", Mime: "text/plain"},
	{URI: "pancake://openapi", Name: "OpenAPI", Text: "Full HTTP API schema, large", Mime: "application/json"},
}

var mcpResourceTemplates = []mcpResource{
	{Template: "pancake://printers/{id}/status", Name: "Printer status", Mime: "application/json"},
	{Template: "pancake://jobs/{id}/summary", Name: "Slice summary", Text: "Result and checks of a slice", Mime: "application/json"},
}

func mcpResources(a *mcpAPI) []mcpResource {
	out := slices.Clone(mcpFixedResources)
	list, _ := a.connections()
	for _, c := range list {
		if c.Printer != "" {
			out = append(out, mcpResource{URI: "pancake://printers/" + url.PathEscape(c.Printer) + "/status", Name: cmp.Or(c.Name, c.Printer) + " status", Mime: "application/json"})
		}
	}
	return out
}

type mcpResourceContent struct {
	URI  string `json:"uri"`
	Mime string `json:"mimeType"`
	Text string `json:"text"`
}

func mcpReadResource(a *mcpAPI, uri string) (*mcpResourceContent, error) {
	out := &mcpResourceContent{URI: uri, Mime: "application/json"}
	show := func(v any, err error) (*mcpResourceContent, error) {
		if err != nil {
			return nil, err
		}
		if result, ok := v.(mcpCallResult); ok {
			out.Text = result.Content[0].Text
		} else {
			out.Text = mcpText(v).Content[0].Text
		}
		return out, nil
	}
	plain := func(path, mime string) (*mcpResourceContent, error) {
		var raw bytes.Buffer
		err := a.get(path, &raw)
		out.Text, out.Mime = strings.TrimSpace(raw.String()), mime
		return out, err
	}
	switch uri {
	case "pancake://fleet":
		return show(mcpFleet(a, mcpArgs{}))
	case "pancake://workspace":
		return show(mcpWorkspace(a, mcpArgs{}))
	case "pancake://settings":
		return show(mcpSettings(a, mcpArgs{}))
	case "pancake://llms":
		return plain("/api/v1/llms.txt", "text/plain")
	case "pancake://openapi":
		return plain("/api/v1/openapi.json", "application/json")
	}
	for prefix, read := range map[string]func(id string) (any, error){
		"pancake://printers/|/status": func(id string) (any, error) {
			return mcpPrinterStatus(a, mcpArgs{"printer": must(json.Marshal(id))})
		},
		"pancake://jobs/|/summary": func(id string) (any, error) {
			in := mcpArgs{"job_id": must(json.Marshal(id))}
			job, err := mcpGetJob(a, in)
			if err != nil {
				return nil, err
			}
			checks, _ := mcpInspect(a, in)
			return map[string]any{"job": job, "checks": checks}, nil
		},
	} {
		start, end, _ := strings.Cut(prefix, "|")
		rest, ok := strings.CutPrefix(uri, start)
		if !ok {
			continue
		}
		if raw, ok := strings.CutSuffix(rest, end); ok {
			if id, err := url.PathUnescape(raw); err == nil && id != "" {
				return show(read(id))
			}
		}
	}
	return nil, mcpBad("resource_unknown", "resources/list and resources/templates/list", "there is no resource %s", uri)
}

type mcpPromptArg struct {
	Name     string `json:"name"`
	Text     string `json:"description"`
	Required bool   `json:"required,omitempty"`
}

type mcpPromptSpec struct {
	Name string         `json:"name"`
	Text string         `json:"description"`
	Args []mcpPromptArg `json:"arguments"`
	body string
}

var mcpPrompts = []mcpPromptSpec{
	{"slice-and-print", "Slice a model, check it and print it", []mcpPromptArg{{"model", "File path, link or sha256", true}, {"printer", "Printer name", false}, {"goal", "Like strong, fast or smooth top", false}},
		`Slice {model} and print it{printer? on |}{goal?, aiming for |}.
1. fleet_overview. {!printer:Pick a printer that is ready and has a suitable filament loaded, and say why.}
2. slice_model with that printer. Use printer_ams to pick the slot. For smooth curved tops try method=nonplanar_top; list_profiles kind=methods shows the others.
3. slice_inspect and slice_render. Look for floating islands, unsupported overhangs, poor adhesion and clearance hits. Fix them with settings or orient, and slice again. slice_compare shows what changed.
4. printer_preflight. Look at the photo: the plate must be empty.
5. Tell me the time, the filament, the tray and anything risky, and ask me before you go on.
6. send_job confirm=true, then printer_status until the first layer is printing.`},
	{"diagnose-print-failure", "Find out why a print failed or looks wrong", []mcpPromptArg{{"printer", "Printer name", true}, {"symptom", "What you see", false}},
		`Find out what went wrong on {printer}{symptom?: |}.
1. printer_status: state, alerts, temperatures, layer. camera_snapshot: what the plate looks like now.
2. If it is still printing and the photo shows spaghetti, a loose part or a blocked nozzle, say so at once and offer printer_control action=pause or printer_skip_objects.
3. reprints action=list printer={printer} for the last print, and settings action=logs query=printer for errors.
4. If its slice is still there, slice_inspect it: first layer contact, overhangs, layer time and flow near the layer where it failed. slice_render mode=layer shows that layer.
5. Give the most likely cause with the evidence, then the smallest change that fixes it. Slice with that change and show slice_compare. Ask me before printing again.`},
	{"compare-profiles", "Slice one model several ways and pick the best", []mcpPromptArg{{"model", "File path, link or sha256", true}, {"printer", "Printer name", true}, {"profiles", "Processes, methods or settings to compare", false}},
		`Compare ways to slice {model} for {printer}{profiles?: |}.
1. list_profiles kind=processes and kind=methods for the exact names. {!profiles:Pick three that differ in a way that matters for this model.}
2. slice_model once for each, changing one thing at a time.
3. slice_compare each against the first, and slice_inspect the ones with warnings. slice_render color_by=speed or flow where it helps.
4. Show a small table with time, filament, risky spots and curved top area, then recommend one and say what it costs.`},
	{"fleet-dispatch", "Spread waiting prints over the printers", []mcpPromptArg{{"jobs", "Slices or models to print; empty means the queue", false}},
		`Get the waiting prints running{jobs?: |}.
1. fleet_overview and print_queue action=list. Each queue item lists which printers fit and what is in the way.
2. Match prints to printers by model, nozzle and loaded filament. Put the longest prints on the printers that are free first.
3. print_queue action=add for anything new, with a printer when only one fits.
4. For each printer that is ready, camera_snapshot to see that its plate is empty.
5. Show me the plan as a list of printer, file, filament and time. After I agree, print_queue action=start with bed_cleared=true and confirm=true, one printer at a time.
6. Finish with what is printing, what waits and what needs me, like a filament change.`},
	{"direct-printer-escape-hatch", "Talk to a printer directly when no tool covers it", []mcpPromptArg{{"printer", "Printer name", true}, {"task", "What you need", true}},
		`Do this on {printer}: {task}
1. Try the built-in tools first: printer_control, printer_device, printer_ams, printer_macro with gcode, then api.
2. If none fits, printer_credentials gives the address, login and protocol details: MQTT and FTPS for Bambu, HTTP for Moonraker, OctoPrint, PrusaLink, Duet and Repetier.
3. Read before you write. Ask for the state first, and check that nothing is printing.
4. Tell me the exact command and what it moves or heats, and wait for my OK.
5. Never print the access code or key in your answers, files or logs, and never send it anywhere but to that printer.
6. printer_status afterwards to confirm it worked.`},
}

func mcpPromptList() []mcpPromptSpec { return mcpPrompts }

func mcpPrompt(name string, args map[string]string) (any, error) {
	at := slices.IndexFunc(mcpPrompts, func(p mcpPromptSpec) bool { return p.Name == name })
	if at < 0 {
		names := []string{}
		for _, p := range mcpPrompts {
			names = append(names, p.Name)
		}
		return nil, fmt.Errorf("there is no prompt %q, use one of %s", name, strings.Join(names, ", "))
	}
	p := mcpPrompts[at]
	text := p.body
	for _, param := range p.Args {
		value := strings.TrimSpace(args[param.Name])
		if value == "" && param.Required {
			return nil, fmt.Errorf("%s needs %s", name, param.Name)
		}
		text = mcpFill(text, param.Name, value)
	}
	return map[string]any{"description": p.Text, "messages": []any{map[string]any{"role": "user", "content": mcpContent{Type: "text", Text: strings.ReplaceAll(text, " \n", "\n")}}}}, nil
}

func mcpFill(text, name, value string) string {
	for _, form := range []struct {
		open string
		show func(inside string) string
	}{
		{"{" + name + "?", func(inside string) string {
			if value == "" {
				return ""
			}
			return strings.Replace(inside, "|", value, 1)
		}},
		{"{!" + name + ":", func(inside string) string {
			if value != "" {
				return ""
			}
			return inside
		}},
	} {
		for {
			start := strings.Index(text, form.open)
			if start < 0 {
				break
			}
			end := start + strings.Index(text[start:], "}")
			text = text[:start] + form.show(text[start+len(form.open):end]) + text[end+1:]
		}
	}
	return strings.ReplaceAll(text, "{"+name+"}", value)
}
