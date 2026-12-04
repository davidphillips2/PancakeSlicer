package resolve

import (
	"encoding/json"
	"slices"
	"testing"
)

func nozzlePreset(config map[string]json.RawMessage, nozzle float64) *Preset {
	return &Preset{Nozzle: nozzle, Config: config}
}

func rawList(v string) json.RawMessage { return json.RawMessage(v) }

func checkList(t *testing.T, out map[string]json.RawMessage, key string, want []string) {
	t.Helper()
	got := ConfigList(out[key])
	if !slices.Equal(got, want) {
		t.Errorf("%s = %v, want %v", key, got, want)
	}
}

func TestNozzleValuesPerNozzleFields(t *testing.T) {
	t.Run("offset only on second nozzle", func(t *testing.T) {
		machine := nozzlePreset(map[string]json.RawMessage{
			"printer_extruder_id": rawList(`["1","2"]`),
			"extruder_offset":     rawList(`["0x0","0x0"]`),
		}, 0.6)
		side := nozzlePreset(map[string]json.RawMessage{}, 0.4)
		off := [2]float64{26, 0}
		out := nozzleValues(machine, []*Preset{machine, side}, []Nozzle{
			{Variant: "a", Diameter: 0.6},
			{Variant: "b", Diameter: 0.4, Offset: &off},
		})
		checkList(t, out, "extruder_offset", []string{"0x0", "26x0"})
		checkList(t, out, "nozzle_diameter", []string{"0.6", "0.4"})
		if _, ok := out["nozzle_volume_type"]; ok {
			t.Errorf("nozzle_volume_type written though no nozzle declares it: %s", out["nozzle_volume_type"])
		}
	})

	t.Run("offset only on first nozzle", func(t *testing.T) {
		machine := nozzlePreset(map[string]json.RawMessage{
			"printer_extruder_id": rawList(`["1","2"]`),
		}, 0.6)
		side := nozzlePreset(map[string]json.RawMessage{}, 0.4)
		off := [2]float64{-12, 1}
		out := nozzleValues(machine, []*Preset{machine, side}, []Nozzle{
			{Variant: "a", Diameter: 0.6, Offset: &off},
			{Variant: "b", Diameter: 0.4},
		})
		checkList(t, out, "extruder_offset", []string{"-12x1", "0x0"})
	})

	t.Run("volume only on second nozzle", func(t *testing.T) {
		machine := nozzlePreset(map[string]json.RawMessage{
			"printer_extruder_id": rawList(`["1","2"]`),
			"nozzle_volume_type":  rawList(`["Standard","Standard"]`),
		}, 0.6)
		side := nozzlePreset(map[string]json.RawMessage{}, 0.4)
		out := nozzleValues(machine, []*Preset{machine, side}, []Nozzle{
			{Variant: "a", Diameter: 0.6},
			{Variant: "b", Diameter: 0.4, Volume: "High Flow"},
		})
		checkList(t, out, "nozzle_volume_type", []string{"Standard", "High Flow"})
	})

	t.Run("second variant value survives its column", func(t *testing.T) {
		machine := nozzlePreset(map[string]json.RawMessage{
			"printer_extruder_id": rawList(`["1","2"]`),
			"nozzle_volume_type":  rawList(`["Standard","Standard"]`),
		}, 0.6)
		side := nozzlePreset(map[string]json.RawMessage{
			"nozzle_volume_type": rawList(`["Standard","High Flow"]`),
		}, 0.4)
		out := nozzleValues(machine, []*Preset{machine, side}, []Nozzle{
			{Variant: "a", Diameter: 0.6, Volume: "Standard"},
			{Variant: "b", Diameter: 0.4},
		})
		checkList(t, out, "nozzle_volume_type", []string{"Standard", "High Flow"})
	})

	t.Run("machine list indexed by extruder id", func(t *testing.T) {
		machine := nozzlePreset(map[string]json.RawMessage{
			"printer_extruder_id": rawList(`["2","1","4","3"]`),
			"extruder_offset":     rawList(`["7x0","5x0","9x0","11x0"]`),
		}, 0.6)
		side := nozzlePreset(map[string]json.RawMessage{}, 0.4)
		off := [2]float64{5, 0}
		out := nozzleValues(machine, []*Preset{machine, side}, []Nozzle{
			{Variant: "a", Diameter: 0.6, Offset: &off},
			{Variant: "b", Diameter: 0.4, Type: "Direct Drive"},
		})
		checkList(t, out, "extruder_type", []string{"Direct Drive", "Direct Drive"})
		checkList(t, out, "extruder_offset", []string{"5x0", "7x0"})
	})
}
