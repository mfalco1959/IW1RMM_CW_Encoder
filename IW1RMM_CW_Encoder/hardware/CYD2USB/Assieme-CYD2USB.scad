// IW1RMM CW Encoder — CYD2USB, scritta 5,5 mm.
// Questo assieme serve per la visualizzazione, non per stampare tutti i pezzi sovrapposti.
// Importare separatamente i quattro STL nella sottocartella stl/ per la stampa.
vista_esplosa = false; // [false,true]
trasparente = false; // [false,true]
distanza = 24; // [5:1:35]
module parte(nome, pos=[0,0,0], colore=[0.6,0.6,0.6,1]) {
    color(colore) translate(pos) import(str("stl/",nome),convexity=10);
}
parte("Case-Rear_Panel-CYD2USB.stl",[0,0,0],[0.25,0.29,0.34,1]);
parte("Washer.stl",[0,0,vista_esplosa ? distanza : 0],[0.80,0.66,0.34,1]);
parte("Speaker-Cap.stl",[0,0,vista_esplosa ? distanza : 0],[0.48,0.68,0.36,1]);
parte("Case-Front_Panel-CYD2USB.stl",[0,0,vista_esplosa ? 2*distanza : 0],[0.24,0.49,0.64,trasparente ? 0.25 : 1]);
